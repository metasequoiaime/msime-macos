#include "settings/update_check.h"

#include "config/ime_config.h"
#include "ipc/ipc.h"
#include "msime_version.h"
#include "settings/native/native_settings_update_download.h"
#include "settings/settings_launcher.h"
#include "settings/update_channel.h"
#include "platform/mac/string_convert.h"
#include "platform/mac/workspace.h"
#include "utils/http_client.h"

#include <Windows.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace update_check
{
namespace
{
constexpr char kManifestUrl[] = "https://msime.app/update.json";

using Clock = std::chrono::steady_clock;

std::mutex &Mutex()
{
    static std::mutex mutex;
    return mutex;
}

// 上一轮探测结果：比本机新的版本号，没有时为空。
std::string &PendingVersionSlot()
{
    static std::string version;
    return version;
}

// 正在进行的探测，避免轮询间隔内叠两轮。
bool &Running()
{
    static bool running = false;
    return running;
}

std::wstring Widen(const std::string &text)
{
    return msime::text::Utf8ToWide(text);
}

std::string Narrow(const std::wstring &wide)
{
    return msime::text::WideToUtf8(wide);
}

// GET 一个文本地址。成功返回 true。与其它联网路径一致地走用户配置的代理。
// macOS：WinHTTP（四项超时 10 秒、跟随重定向、响应体上限 1MB）换成 libcurl。
bool HttpGetText(const std::string &url, std::string &body)
{
    HttpClient::Request request;
    request.url = url;
    request.connect_timeout_ms = 10000;
    request.receive_timeout_ms = 10000;
    request.total_timeout_ms = 40000;
    request.follow_redirects = true;
    request.max_body_bytes = 1024 * 1024;
    HttpClient::Response response = HttpClient::Perform(request);
    if (!response.ok())
        return false;
    body = std::move(response.body);
    return true;
}

// 通知所有已连接的 TSF 客户端。用 worker 管道，因为那里本来就不受焦点客户端限制。
void BroadcastInstallerReady(const std::string &version, const std::filesystem::path &path,
                             const std::string &installer)
{
    // 三段：版本号、安装包绝对路径、安装包文件名。
    std::wstring payload = Widen(version);
    payload += L'\t';
    payload += path.wstring();
    payload += L'\t';
    payload += Widen(installer);
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::UpdateInstallerReady,
                                           payload);
}

struct Candidate
{
    std::string version; // 规范化后的版本号，用来命名目录
    std::string release_url;
    std::string installer;
    std::string sha256;
};

// 解析清单并与当前版本比对。任何一处不合法都判为「没有更新」，不让一条坏数据变成下载。
bool ResolveCandidate(const std::string &body, const update_channel::Version &current, Candidate &candidate)
{
    const nlohmann::json manifest = nlohmann::json::parse(body, nullptr, false);
    if (!manifest.is_object() || !manifest.contains("version") || !manifest["version"].is_string() ||
        !manifest.contains("releaseUrl") || !manifest["releaseUrl"].is_string())
    {
        return false;
    }
    const std::string raw_version = manifest["version"].get<std::string>();
    const std::string release_url = manifest["releaseUrl"].get<std::string>();

    update_channel::Version latest;
    if (!update_channel::Parse(raw_version, latest) || !latest.valid)
        return false;
    // 通道必须一致：正式版只跟正式版比。dev 与 nightly 在调用前就已被挡掉。
    if (latest.kind != update_channel::Kind::Release || current.kind != update_channel::Kind::Release)
        return false;
    if (update_channel::Compare(latest, current) <= 0)
        return false;

    // 发布页地址必须指向本仓库，且 tag 与版本号对得上，避免清单里塞一个任意地址。
    const std::string tag = update_channel::TagFromReleaseUrl(release_url);
    if (tag.empty())
        return false;
    update_channel::Version from_tag;
    if (!update_channel::Parse(tag, from_tag) || update_channel::Compare(from_tag, latest) != 0)
        return false;

    candidate.version = latest.text;
    candidate.release_url = release_url;
    // macOS：同一份 update.json 里 installerName / installerSha256 是 Windows 的 Inno Setup 安装包。
    // macOS 包另起两个字段 macosInstallerName / macosInstallerSha256（MetasequoiaIME_macOS_v<版本>.pkg，
    // 挂在同一个 GitHub Release 上）。清单没有这两个字段就视为这一版没有 macOS 包，不下载。
    candidate.installer = manifest.value("macosInstallerName", std::string());
    candidate.sha256 = manifest.value("macosInstallerSha256", std::string());
    if (candidate.installer.empty() || candidate.sha256.empty())
        return false;
    return true;
}

std::atomic<bool> g_started{false};
std::mutex g_poll_mutex;
std::condition_variable g_poll_cv;
std::thread g_poll_thread;
std::atomic<bool> g_poll_stopping{false};

bool WaitForPollInterval(std::chrono::minutes duration)
{
    std::unique_lock lock(g_poll_mutex);
    return !g_poll_cv.wait_for(lock, duration, [] { return g_poll_stopping.load(std::memory_order_acquire); });
}

void PollLoop()
{
    if (!WaitForPollInterval(std::chrono::minutes(kStartupDelayMinutes)))
        return;
    while (!g_poll_stopping.load(std::memory_order_acquire))
    {
        CheckOnce();
        if (g_poll_stopping.load(std::memory_order_acquire))
            return;
        if (!WaitForPollInterval(std::chrono::minutes(kPollIntervalMinutes)))
            return;
    }
}
} // namespace

std::string CurrentVersion()
{
    return MSIME_PRODUCT_VERSION;
}

std::filesystem::path InstallerDirectory(const std::string &version)
{
    return update_channel::InstallerDirectory(version);
}

std::string PendingVersion()
{
    std::lock_guard lock(Mutex());
    return PendingVersionSlot();
}

bool LaunchPendingInstaller(const std::wstring &requested_installer)
{
    std::string version;
    {
        std::lock_guard lock(Mutex());
        version = PendingVersionSlot();
    }
    if (version.empty())
        return false;
    const std::filesystem::path directory = InstallerDirectory(version);
    if (directory.empty())
        return false;
    const std::filesystem::path path = directory / std::filesystem::path(requested_installer);
    // 只认自己写下的那一份：名字合法、就在这个版本目录里、文件真的存在。
    // 名字的校验函数吃窄字符，这里转一次；文件名一直是 ASCII。
    if (!native_settings::update_download::IsInstallerName(Narrow(requested_installer)))
        return false;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        return false;
    // 安装器会替换本进程和几个面板 exe，先让它们退出，避免 Inno 逼用户重启。
    // （macOS 上面板在输入法进程内，关掉它们只是收起面板；输入法进程本身由 InstallUpdate 的
    // 处理方随后重启。）
    CloseEmojiPanelApplication();
    CloseKeyboardPanelApplication();
    CloseHandwritingPanelApplication();
    // macOS：安装包是 .pkg，交给系统「安装器」打开（需要的授权由它向用户要）；不带参数，
    // 让用户在安装器里自己确认。参考实现是 ShellExecute 打开 Inno Setup 安装程序走 UAC。
    return msime::mac::workspace::OpenFile(path.string());
}

void CheckOnce()
{
    {
        std::lock_guard lock(Mutex());
        if (Running())
            return;
        Running() = true;
    }
    const auto done = [](const std::string &version) {
        std::lock_guard lock(Mutex());
        PendingVersionSlot() = version;
        Running() = false;
    };

    // 只有正式版参与。dev 与 nightly 的清单不由官网提供，版本比较也没有意义。
    update_channel::Version current;
    if (!update_channel::Parse(CurrentVersion(), current) || !current.valid ||
        !update_channel::SupportsAutoUpdate(current) || current.kind != update_channel::Kind::Release)
    {
        done(std::string());
        return;
    }
    if (!GetConfiguredAutoDownloadUpdate())
    {
        done(std::string());
        return;
    }

    // 缓存穿透：加一个时间戳，免得 CDN 一直返回旧清单。
    const long long stamp = std::chrono::system_clock::now().time_since_epoch().count();
    std::string body;
    if (!HttpGetText(std::string(kManifestUrl) + "?t=" + std::to_string(stamp), body))
    {
        done(std::string());
        return;
    }

    Candidate candidate;
    if (!ResolveCandidate(body, current, candidate))
    {
        done(std::string());
        return;
    }
    if (!native_settings::update_download::IsInstallerName(candidate.installer) ||
        !native_settings::update_download::IsSha256Hex(candidate.sha256))
    {
        done(std::string());
        return;
    }

    const std::filesystem::path directory = InstallerDirectory(candidate.version);
    if (directory.empty())
    {
        done(std::string());
        return;
    }
    const std::filesystem::path existing = directory / std::filesystem::path(candidate.installer);
    const auto now_seconds = [] {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count());
    };
    const auto write_progress = [&](update_channel::DownloadProgress::State state, std::uint64_t received,
                                    std::uint64_t total, const std::string &reason) {
        update_channel::DownloadProgress progress;
        progress.state = state;
        progress.version = candidate.version;
        progress.received = received;
        progress.total = total;
        progress.reason = reason;
        progress.updated_at = now_seconds();
        update_channel::WriteProgress(progress);
    };
    const auto download = [&]() {
        native_settings::update_download::Request request;
        request.current_version = CurrentVersion();
        request.release_url = candidate.release_url;
        request.installer_name = candidate.installer;
        request.installer_sha256 = candidate.sha256;
        request.directory = directory;
        // 每收一块就写一次进度，设置页靠它显示百分比。写的是临时文件加改名，
        // 读的一侧不会看到半截内容。
        request.on_progress = [&write_progress](std::uint64_t received, std::uint64_t total) {
            write_progress(update_channel::DownloadProgress::State::Downloading, received, total, {});
        };
        const native_settings::update_download::Result result = native_settings::update_download::Download(request);
        if (result.outcome == native_settings::update_download::Outcome::Ok)
            return true;
        write_progress(update_channel::DownloadProgress::State::Failed, 0, 0,
                       result.message.empty() ? std::string("下载失败") : result.message);
        return false;
    };

    std::error_code ec;
    bool ready = false;
    if (std::filesystem::is_regular_file(existing, ec))
    {
        // 目录里已经有同名文件：摘要对得上就直接用，对不上说明上次没写完整或被换掉了，
        // 删掉重下。不能只看文件存在就当成可用。
        ready = native_settings::update_download::FileMatchesDigest(existing, candidate.sha256);
        if (!ready)
            std::filesystem::remove(existing, ec);
    }
    if (!ready)
        ready = download();
    if (!ready)
    {
        done(std::string());
        return;
    }
    // 已经下过并校验过了，只差提示。进度停在「等待安装」，设置页据此显示提示。
    write_progress(update_channel::DownloadProgress::State::Ready, 0, 0, {});
    done(candidate.version);
    BroadcastInstallerReady(candidate.version, existing, candidate.installer);
}

void StartPolling()
{
    std::lock_guard lock(g_poll_mutex);
    if (g_started.exchange(true))
        return;
    g_poll_stopping.store(false, std::memory_order_release);
    try
    {
        g_poll_thread = std::thread(PollLoop);
    }
    catch (...)
    {
        g_started.store(false);
    }
}

void StopPolling()
{
    std::thread worker;
    {
        std::lock_guard lock(g_poll_mutex);
        g_poll_stopping.store(true, std::memory_order_release);
        worker = std::move(g_poll_thread);
    }
    g_poll_cv.notify_all();
    if (worker.joinable())
        worker.join();
    g_started.store(false);
}
} // namespace update_check
