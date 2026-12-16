// macOS：参考实现的 wWinMain（独立 exe、单实例锁、启动遮罩、自己的消息循环）改成输入法进程内的
// 打开 / 关闭，由 panels/panel_host_mac 注册给 settings_launcher 的 Open/CloseEmojiPanelApplication。
// 单实例 = 已打开时只把窗口提到最前（参考实现 ActivateExistingInstance）。启动遮罩见
// mac/emoji_panel_splash_mac.cpp。
#include "EmojiPanel.h"

#include "msimeui/Application.h"
#include "msimeui/Scene.h"
#include "msimeui/Theme.h"
#include "msimeui/Window.h"
#include "msimeui/mac/HostWindow.h"
#include "panels/panel_host_mac.h"
#include "utils/surface_theme_config.h"

#include <memory>

namespace
{
constexpr wchar_t kWindowClassName[] = L"msimeui.EmojiPanel";

void ApplyHostChrome(HWND hwnd, bool)
{
    if (!hwnd)
    {
        return;
    }
    // DWMWCP_ROUND → 宿主窗口圆角；深色标题栏（DWMWA_USE_IMMERSIVE_DARK_MODE）对无边框面板无意义。
    msimeui::mac::SetHostCornerRadius(hwnd, 8.0f);
    msimeui::mac::SetHostHasShadow(hwnd, true);
}

std::unique_ptr<msimeui::Window> CreateEmojiPanelWindow()
{
    if (!msimeui::Application::Initialize())
    {
        return nullptr;
    }

    const bool lightTheme = SurfaceThemeConfig::IsLight("theme_emoji");
    msimeui::Theme theme;
    if (!lightTheme)
    {
        theme.windowBackground = Quartz::ColorF(0x202027);
        theme.surface = Quartz::ColorF(0x202027);
        theme.borderStrong = Quartz::ColorF(0x45454F);
        theme.primary = Quartz::ColorF(0x8C55A2);
        theme.primaryFocusStrong = Quartz::ColorF(0xD88BDE);
        theme.textPrimary = Quartz::ColorF(0xF5F5F7);
        theme.textSecondary = Quartz::ColorF(0xC9C9D0);
    }
    else
    {
        theme.primary = Quartz::ColorF(0x7A3E91);
        theme.primaryFocusStrong = Quartz::ColorF(0x9A62AD);
    }
    msime::panels::ScopedPanelTheme themeScope(theme);

    // Window sizes are physical pixels; the panel renders its design surface at 2/3 scale.
    auto window = std::make_unique<msimeui::Window>(kWindowClassName, L"表情与符号", 550, 610);
    // WS_EX_NOACTIVATE：点表情不让面板成为 key window，文本框保持输入焦点、表情才能上屏。
    // 搜索框需要键盘时由 EmojiPanel 临时打开 key window（msime::panels::SetPanelKeyboardFocus）。
    window->SetWindowStyle(WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE);
    window->SetDragRegionHeight(56.0f * 2.0f / 3.0f);
    window->SetRoundedCorners(true);
    window->SetBackgroundColor(theme.windowBackground);
    if (!window->Create())
    {
        return nullptr;
    }

    const HWND hwnd = window->GetHandle();
    msime::panels::InstallPanelTheme(hwnd, theme);
    ApplyHostChrome(hwnd, lightTheme);

    auto scene = std::make_unique<msimeui::Scene>();
    scene->SetRoot(std::make_shared<msimeui::EmojiPanel>(lightTheme));
    window->SetScene(std::move(scene));
    window->Relayout();
    return window;
}
} // namespace

bool OpenEmojiPanelInProcess()
{
    return msime::panels::OpenPanel(msime::panels::PanelKind::Emoji, &CreateEmojiPanelWindow);
}

bool CloseEmojiPanelInProcess()
{
    return msime::panels::ClosePanel(msime::panels::PanelKind::Emoji);
}
