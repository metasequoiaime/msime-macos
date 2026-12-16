#pragma once

// 设置 app 的 AppKit 外壳（macOS 新增，ObjC++ 实现在 settings_app_mac.mm）。参考实现在 settings_app.cpp 里
// 直接用 Win32 / DWM 做的那几件事（窗口类、单实例激活、深浅色标题栏、最小尺寸、最小化 / 最大化、
// 系统主题广播）在这里有对应物；业务逻辑仍在 settings_app.cpp。全部只在主线程调用。

#include <windows.h>

#include <functional>
#include <string>

namespace settings_mac
{
struct AppCallbacks
{
    // 菜单「退出」/ Cmd+Q / 系统要求退出（注销、关机）：真正关闭（参考实现的 kQuitSettings）。
    std::function<void()> quit;
    // 点 Dock 图标重新打开（窗口驻留隐藏时）：参考实现里再次启动 exe 走 kActivateExistingWindow。
    std::function<void()> reopen;
    // 系统深浅色切换（参考实现的 WM_SETTINGCHANGE "ImmersiveColorSet"）。
    std::function<void()> systemThemeChanged;
};

// 普通的激活式 app：Dock 图标、主菜单（关于 / 隐藏 / 退出，窗口菜单的关闭 Cmd+W、最小化 Cmd+M）。
// 没有「编辑」菜单：Cmd+C / V / X / A / Z 交给 msimeui 的文本框（Command 报告为 Ctrl）。
void InitializeApplication(const AppCallbacks &callbacks);

// 设置窗口外观：无系统标题栏（页面自己画标题栏与按钮，同参考实现的自绘 caption）、圆角阴影、可缩放、
// 可最小化，最小尺寸 minWidth × minHeight（WM_GETMINMAXINFO）。
void ConfigureSettingsWindow(HWND hwnd, int minWidth, int minHeight);
// DWMWA_USE_IMMERSIVE_DARK_MODE 的对应物：窗口的 NSAppearance（影响系统画的面板、菜单、颜色面板）。
void SetWindowDarkAppearance(HWND hwnd, bool dark);

// 窗口状态与 WM_SYSCOMMAND 的对应物。
bool IsWindowMinimized(HWND hwnd);
bool IsWindowZoomed(HWND hwnd);
void MinimizeWindow(HWND hwnd);
void ToggleZoomWindow(HWND hwnd);
// ShowWindow(SW_RESTORE / SW_SHOW) + SetForegroundWindow：反最小化、显示、激活本 app。
void ActivateWindow(HWND hwnd);
// ShowWindow(SW_HIDE)：隐藏窗口（驻留）。
void HideWindow(HWND hwnd);

// 已有实例时（单实例锁被占）：把它带到前台。about 为 true 时让它打开「关于」页。
void ActivateExistingInstance(bool about);
// 监听启动器（settings_launcher.cpp）发来的三条分布式通知，回调在主线程。
void ObserveLauncherNotifications(std::function<void()> activate, std::function<void()> about,
                                  std::function<void()> quit);
} // namespace settings_mac
