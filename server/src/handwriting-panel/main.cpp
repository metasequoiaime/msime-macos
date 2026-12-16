// macOS：参考实现的 wWinMain（独立 exe、单实例锁、自己的消息循环）改成输入法进程内的打开 / 关闭，
// 由 panels/panel_host_mac 注册给 settings_launcher 的 Open/CloseHandwritingPanelApplication。
// 单实例 = 已打开时只把窗口提到最前；窗口是非激活 NSPanel，不抢文本框的焦点。
#include "HandwritingPanel.h"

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
std::unique_ptr<msimeui::Window> CreateHandwritingPanelWindow()
{
    if (!msimeui::Application::Initialize())
        return nullptr;

    const bool lightTheme = SurfaceThemeConfig::IsLight("theme_handwriting");
    msimeui::Theme theme;
    if (!lightTheme)
    {
        theme.windowBackground = Quartz::ColorF(0x202027);
        theme.surface = Quartz::ColorF(0x292A31);
        theme.borderStrong = Quartz::ColorF(0x45454F);
        theme.primary = Quartz::ColorF(0x8C55A2);
        theme.primaryFocusStrong = Quartz::ColorF(0xD88BDE);
        theme.textPrimary = Quartz::ColorF(0xF5F5F7);
        theme.textSecondary = Quartz::ColorF(0xB8B8C0);
    }
    msime::panels::ScopedPanelTheme themeScope(theme);

    auto window = std::make_unique<msimeui::Window>(L"msimeui.HandwritingDemo",
                                                    L"水杉手写识别板", 980, 650);
    // WS_EX_NOACTIVATE：书写、点候选都不让面板成为 key window，文本框保持输入焦点。
    window->SetWindowStyle(WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE);
    window->SetDragRegionHeight(38.0f);
    window->SetRoundedCorners(true);
    window->SetBackgroundColor(theme.windowBackground);
    if (!window->Create())
        return nullptr;
    msime::panels::InstallPanelTheme(window->GetHandle(), theme);

    auto scene = std::make_unique<msimeui::Scene>();
    scene->SetRoot(std::make_shared<msimeui::HandwritingPanel>(lightTheme));
    window->SetScene(std::move(scene));
    return window;
}
} // namespace

bool OpenHandwritingPanelInProcess()
{
    return msime::panels::OpenPanel(msime::panels::PanelKind::Handwriting, &CreateHandwritingPanelWindow);
}

bool CloseHandwritingPanelInProcess()
{
    return msime::panels::ClosePanel(msime::panels::PanelKind::Handwriting);
}
