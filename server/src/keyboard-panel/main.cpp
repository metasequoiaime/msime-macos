// macOS：参考实现的 wWinMain（独立 exe、单实例锁、自己的消息循环）改成输入法进程内的打开 / 关闭，
// 由 panels/panel_host_mac 注册给 settings_launcher 的 Open/CloseKeyboardPanelApplication。
#include "KeyboardPanel.h"

#include "msimeui/Application.h"
#include "msimeui/Scene.h"
#include "msimeui/Theme.h"
#include "msimeui/Window.h"
#include "panels/panel_host_mac.h"
#include "utils/surface_theme_config.h"

#include <memory>

namespace
{
std::unique_ptr<msimeui::Window> CreateKeyboardPanelWindow()
{
    if (!msimeui::Application::Initialize())
        return nullptr;

    const bool lightTheme = SurfaceThemeConfig::IsLight("theme_screen_keyboard");
    msimeui::Theme theme;
    if (!lightTheme)
    {
        theme.windowBackground = Quartz::ColorF(0x17181D);
        theme.surface = Quartz::ColorF(0x17181D);
        theme.textPrimary = Quartz::ColorF(0xF1F1F3);
        theme.textSecondary = Quartz::ColorF(0xAEB0B7);
    }
    msime::panels::ScopedPanelTheme themeScope(theme);

    auto window = std::make_unique<msimeui::Window>(L"msimeui.ScreenKeyboard", L"屏幕键盘", 1100, 400);
    // Keep the keyboard visible above the active application without taking
    // focus away from the text field that should receive its synthetic input.
    window->SetWindowStyle(WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST);
    window->SetDragRegionHeight(28.0f);
    window->SetRoundedCorners(true);
    window->SetBackgroundColor(theme.windowBackground);
    // Horizontally centered, just above the Dock (work-area bottom).
    window->SetInitialPlacement(msimeui::WindowInitialPlacement::BottomCenter, 12);
    if (!window->Create())
        return nullptr;
    msime::panels::InstallPanelTheme(window->GetHandle(), theme);

    auto scene = std::make_unique<msimeui::Scene>();
    scene->SetRoot(std::make_shared<msimeui::KeyboardPanel>(lightTheme));
    window->SetScene(std::move(scene));
    return window;
}
} // namespace

bool OpenKeyboardPanelInProcess()
{
    return msime::panels::OpenPanel(msime::panels::PanelKind::Keyboard, &CreateKeyboardPanelWindow);
}

bool CloseKeyboardPanelInProcess()
{
    return msime::panels::ClosePanel(msime::panels::PanelKind::Keyboard);
}
