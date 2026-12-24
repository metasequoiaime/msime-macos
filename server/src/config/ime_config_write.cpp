// 把设置写回 config.toml（批量、保留格式、先校验再原子替换），并通知 Server 重新加载配置或切换输入方案。
#include "config/ime_config_internal.h"
#include <Windows.h>
#include <cwchar>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>
#include "defines/defines.h"
#include "platform/mac/aux_channel.h"
#include "platform/mac/main_thread.h"

#include <memory>
#include <mutex>

using namespace ime_config_detail;

namespace ime_config_detail
{
bool WriteConfiguredValues(const std::vector<ConfigValueUpdate> &updates)
{
    ConfigFileLock lock;
    if (!lock)
        return false;
    std::error_code exists_error;
    const bool config_exists = std::filesystem::is_regular_file(g_config_path, exists_error);
    const auto config_size =
        config_exists ? std::filesystem::file_size(g_config_path, exists_error) : std::uintmax_t{0};
    std::string text = ReadFileText(g_config_path);
    if (!TomlTextIsParseable(text))
    {
        if (config_exists && config_size > 0 && text.empty())
        {
            return false;
        }
        text = ReadFileText(g_config_path.parent_path() / kConfigTemplateFileName);
        if (!TomlTextIsParseable(text))
        {
            return false;
        }
    }

    for (const auto &update : updates)
    {
        // 所有凭证写入都经过这里，在此统一加密，不必让每个 setter 各自记得。
        const auto value = ProtectCredentialLiteral(update.key, update.value);
        if (!value)
            return false;
        if (!ReplaceTomlValuePreservingFormatting(text, update.section, update.key, *value) &&
            !InsertTomlValuePreservingFormatting(text, update.section, update.key, *value))
        {
            return false;
        }
    }

    try
    {
        (void)toml::parse(text);
    }
    catch (const toml::parse_error &)
    {
        return false;
    }

    // Write a temp file and rename it so a crash can never leave the user with a truncated config. This only makes the
    // directory entry swap atomic: there is no FlushFileBuffers, so a power loss can still lose the contents.
    if (!WriteFileTextAtomically(g_config_path, text))
    {
        return false;
    }

    RememberConfigWriteTime(text);
    NotifyImeServerConfigChanged();
    return true;
}

bool WriteConfiguredValue(const std::string &section, const std::string &key, const std::string &replacement)
{
    return WriteConfiguredValues({{section, key, replacement}});
}
} // namespace ime_config_detail

namespace
{
// macOS：参考实现先 FindWindowW 找候选窗、比对进程号决定走 PostMessage 还是 Aux 管道。这里
// 「同进程」由是否注册了接收函数判断（只有输入法进程里的 window 模块会注册）。
std::mutex g_sink_mutex;
std::shared_ptr<std::function<void(UINT, WPARAM)>> g_sink;

std::shared_ptr<std::function<void(UINT, WPARAM)>> CurrentSink()
{
    std::lock_guard<std::mutex> lock(g_sink_mutex);
    return g_sink;
}

bool SendAuxConfigNotification(const wchar_t *message)
{
    // 这条通知只是「尽快处理一下」的提示，不是配置本身的载体：配置已经落在 config.toml 里，
    // 服务端的 300ms 轮询会独立地把它捡起来。所以这里送不到就直接放弃，不做重试。
    // 参考实现的 WaitNamedPipe(200ms) 对应这里 200ms 的发送超时。
    return msime::mac::SendAuxMessage(message, 0.2);
}
} // namespace

void SetImeServerWindowMessageSink(std::function<void(UINT message, WPARAM wParam)> sink)
{
    std::lock_guard<std::mutex> lock(g_sink_mutex);
    if (sink)
        g_sink = std::make_shared<std::function<void(UINT, WPARAM)>>(std::move(sink));
    else
        g_sink.reset();
}

bool PostImeServerWindowMessage(UINT message, WPARAM wParam)
{
    auto sink = CurrentSink();
    if (!sink)
        return false;
    // PostMessage 的对应物：异步、在主线程（原来窗口过程所在的 UI 线程）上执行。
    msime::mac::PostToMainThread([sink, message, wParam] { (*sink)(message, wParam); });
    return true;
}

namespace ime_config_detail
{
void NotifyImeServer(UINT windowMessage, const wchar_t *auxMessage, WPARAM wParam)
{
    if (PostImeServerWindowMessage(windowMessage, wParam))
    {
        return;
    }

    // 设置 app 是独立进程：经 Aux 通道（CFMessagePort）把同样的文本通知发给输入法进程。
    // 送不到时没有别的后备，输入法进程的配置文件轮询是最终的收敛路径。
    (void)SendAuxConfigNotification(auxMessage);
}
} // namespace ime_config_detail

void NotifyImeServerConfigChanged()
{
    NotifyImeServer(WM_APPLY_IME_CONFIG, L"ConfigChanged");
}

void NotifyImeServerCandidateSkinRefresh()
{
    NotifyImeServer(WM_APPLY_IME_CONFIG, L"CandidateSkinRefresh", 1);
}

void NotifyImeServerInputSchemeChanged()
{
    NotifyImeServer(WM_APPLY_IME_INPUT_SCHEME, L"InputSchemeChanged");
}

bool NotifyImeServerRestart()
{
    // No window message carries a restart, so there is no in-process fallback
    // here: if the Aux channel is unavailable the Server is not running anyway, and
    // the caller reports that instead of silently doing nothing.
    return SendAuxConfigNotification(L"RestartServer");
}

bool NotifyImeServerStopForBackup()
{
    // Same transport as RestartServer. Unlike a restart this is not recoverable by
    // polling: if the channel is unavailable the caller decides whether the Server is
    // already gone or the import has to fail without writing anything.
    return SendAuxConfigNotification(L"StopServerForBackup");
}
