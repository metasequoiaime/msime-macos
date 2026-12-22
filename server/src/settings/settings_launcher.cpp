#include "settings_launcher.h"

#include "platform/mac/app_paths.h"
#include "platform/mac/main_thread.h"
#include "platform/mac/workspace.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace
{
// 内嵌的 .app 以本地化显示名分发，Dock / 应用切换器直接用 bundle 文件名作为提示。
constexpr const char *kSettingsAppNames[] = {"水杉输入法.app", "MetasequoiaImeSettings.app"};

struct PanelHandlers
{
    std::function<bool()> open;
    std::function<bool()> close;
};

std::mutex g_panel_mutex;
std::array<PanelHandlers, 3> g_panels;

PanelHandlers HandlersFor(InProcessPanel panel)
{
    std::lock_guard<std::mutex> lock(g_panel_mutex);
    return g_panels[static_cast<size_t>(panel)];
}

bool RunPanel(InProcessPanel panel, bool open)
{
    const PanelHandlers handlers = HandlersFor(panel);
    const std::function<bool()> &action = open ? handlers.open : handlers.close;
    if (!action)
        // 关闭一个从没打开过的面板算成功，与参考实现 CloseApplication 找不到窗口时一致。
        return !open;
    // 参考实现是 ShellExecute / PostMessage(WM_CLOSE)，都是异步的；面板在主线程上建，投递过去。
    msime::mac::RunOnMainThread([action] { (void)action(); });
    return true;
}

bool SettingsRunning()
{
    return !msime::mac::workspace::RunningApplicationPids(kSettingsBundleId).empty();
}

// 设置窗口被关闭后只是隐藏，进程会再留一段时间。重新打开必须把消息投给它自己处理，不能在这边
// 直接激活窗口：那样它的延迟退出定时器不会取消（参考实现 ActivateSettingsWindow 的同一条理由）。
bool ActivateSettings(const char *notification)
{
    msime::mac::workspace::PostDistributedNotification(notification);
    msime::mac::workspace::ActivateRunningApplication(kSettingsBundleId);
    return true;
}

bool LaunchSettings(const std::vector<std::string> &arguments)
{
    const std::string path = FindSettingsApplicationPath();
    if (path.empty())
        return false;
    return msime::mac::workspace::LaunchApplication(path, arguments, true);
}
} // namespace

std::string FindSettingsApplicationPath()
{
    std::error_code ec;
    if (const char *override_path = std::getenv("METASEQUOIA_IME_SETTINGS_APP");
        override_path != nullptr && override_path[0] == '/' && std::filesystem::exists(override_path, ec))
        return override_path;
    const std::filesystem::path bundle = msime::mac::EnclosingAppBundle();
    if (!bundle.empty())
    {
        for (const char *folder : {"Applications", "Helpers", "Resources", "MacOS"})
        {
            for (const char *name : kSettingsAppNames)
            {
                const std::filesystem::path candidate = bundle / "Contents" / folder / name;
                if (std::filesystem::exists(candidate, ec))
                    return candidate.string();
            }
        }
    }
    for (const char *name : kSettingsAppNames)
    {
        const std::filesystem::path sibling = msime::mac::ExecutableDirectory() / name;
        if (std::filesystem::exists(sibling, ec))
            return sibling.string();
    }
    return msime::mac::workspace::ApplicationPathForBundleId(kSettingsBundleId);
}

void SetInProcessPanelHandlers(InProcessPanel panel, std::function<bool()> open, std::function<bool()> close)
{
    std::lock_guard<std::mutex> lock(g_panel_mutex);
    g_panels[static_cast<size_t>(panel)] = {std::move(open), std::move(close)};
}

bool OpenSettingsApplication()
{
    if (SettingsRunning())
        return ActivateSettings(kSettingsActivateNotification);
    return LaunchSettings({});
}

bool OpenSettingsAboutApplication()
{
    if (SettingsRunning())
        return ActivateSettings(kSettingsAboutNotification);
    return LaunchSettings({"--about"});
}

// 这是真正要求退出的通道（Server 自己也要终止），所以发 quit 而不是让窗口关闭
// ——后者现在只把窗口隐藏起来，会把设置进程留在 Server 之后。
bool CloseSettingsApplication()
{
    if (!SettingsRunning())
        return true;
    msime::mac::workspace::PostDistributedNotification(kSettingsQuitNotification);
    return true;
}

bool OpenEmojiPanelApplication()
{
    return RunPanel(InProcessPanel::Emoji, true);
}

bool CloseEmojiPanelApplication()
{
    return RunPanel(InProcessPanel::Emoji, false);
}

bool OpenKeyboardPanelApplication()
{
    return RunPanel(InProcessPanel::Keyboard, true);
}

bool CloseKeyboardPanelApplication()
{
    return RunPanel(InProcessPanel::Keyboard, false);
}

bool OpenHandwritingPanelApplication()
{
    return RunPanel(InProcessPanel::Handwriting, true);
}

bool CloseHandwritingPanelApplication()
{
    return RunPanel(InProcessPanel::Handwriting, false);
}
