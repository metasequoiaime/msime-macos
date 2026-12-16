// 设置 app 的 AppKit 外壳，见 settings_app_mac.h。
// winshim 的 BOOL 是 int，objc 的是 bool：Win32 名字的头包在 BOOL 改名里，再 #import AppKit
// （同 ui/src/mac/WinPrelude.h）。
#define BOOL MSIME_WIN_BOOL
#include <windows.h>
#include "settings/mac/settings_app_mac.h"
#include "msimeui/mac/HostWindow.h"
#undef BOOL

#include "platform/mac/workspace.h"
#include "settings/settings_launcher.h"

#import <AppKit/AppKit.h>

namespace
{
settings_mac::AppCallbacks &Callbacks()
{
    static settings_mac::AppCallbacks callbacks;
    return callbacks;
}

NSWindow *WindowOf(HWND hwnd)
{
    return hwnd ? (__bridge NSWindow *)msimeui::mac::GetNSWindow(hwnd) : nil;
}
} // namespace

@interface MSSettingsAppDelegate : NSObject <NSApplicationDelegate>
@end

@implementation MSSettingsAppDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender
{
    // 退出走 settings_app.cpp 的 CloseSettings：先排空 worker 上已接受的写入，再由它 PostQuitMessage。
    if (Callbacks().quit)
    {
        Callbacks().quit();
        return NSTerminateCancel;
    }
    return NSTerminateNow;
}

- (BOOL)applicationShouldHandleReopen:(NSApplication *)sender hasVisibleWindows:(BOOL)flag
{
    if (Callbacks().reopen)
        Callbacks().reopen();
    return NO;
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender
{
    return NO;
}

- (void)quitSettings:(id)sender
{
    if (Callbacks().quit)
        Callbacks().quit();
    else
        [NSApp terminate:nil];
}

- (void)closeSettingsWindow:(id)sender
{
    // Cmd+W：同标题栏的关闭按钮（WM_CLOSE → 隐藏 / 驻留）。
    NSWindow *window = NSApp.keyWindow ?: NSApp.mainWindow;
    if (HWND hwnd = msimeui::mac::HwndFromNSWindow((__bridge void *)window))
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

- (void)minimizeSettingsWindow:(id)sender
{
    NSWindow *window = NSApp.keyWindow ?: NSApp.mainWindow;
    [window miniaturize:nil];
}

- (void)systemThemeChanged:(NSNotification *)notification
{
    if (Callbacks().systemThemeChanged)
        Callbacks().systemThemeChanged();
}
@end

namespace settings_mac
{
void InitializeApplication(const AppCallbacks &callbacks)
{
    Callbacks() = callbacks;
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    static MSSettingsAppDelegate *delegate = [[MSSettingsAppDelegate alloc] init];
    NSApp.delegate = delegate;

    NSMenu *mainMenu = [[NSMenu alloc] initWithTitle:@""];
    NSMenuItem *appItem = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"水杉输入法设置"];
    [appMenu addItemWithTitle:@"隐藏水杉输入法设置" action:@selector(hide:) keyEquivalent:@"h"];
    NSMenuItem *hideOthers = [appMenu addItemWithTitle:@"隐藏其他" action:@selector(hideOtherApplications:)
                                         keyEquivalent:@"h"];
    hideOthers.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
    [appMenu addItem:[NSMenuItem separatorItem]];
    NSMenuItem *quit = [appMenu addItemWithTitle:@"退出水杉输入法设置" action:@selector(quitSettings:)
                                   keyEquivalent:@"q"];
    quit.target = delegate;
    appItem.submenu = appMenu;
    [mainMenu addItem:appItem];

    NSMenuItem *windowItem = [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    NSMenu *windowMenu = [[NSMenu alloc] initWithTitle:@"窗口"];
    NSMenuItem *minimize = [windowMenu addItemWithTitle:@"最小化" action:@selector(minimizeSettingsWindow:)
                                          keyEquivalent:@"m"];
    minimize.target = delegate;
    NSMenuItem *close = [windowMenu addItemWithTitle:@"关闭" action:@selector(closeSettingsWindow:)
                                       keyEquivalent:@"w"];
    close.target = delegate;
    windowItem.submenu = windowMenu;
    [mainMenu addItem:windowItem];
    NSApp.mainMenu = mainMenu;
    NSApp.windowsMenu = windowMenu;

    // 系统深浅色切换（AppKit 没有公开的普通通知，系统设置会广播这一条分布式通知）。
    [[NSDistributedNotificationCenter defaultCenter] addObserver:delegate
                                                        selector:@selector(systemThemeChanged:)
                                                            name:@"AppleInterfaceThemeChangedNotification"
                                                          object:nil];
}

void ConfigureSettingsWindow(HWND hwnd, int minWidth, int minHeight)
{
    NSWindow *window = WindowOf(hwnd);
    if (!window)
        return;
    // 无边框（页面自绘标题栏）但能最小化、缩放；仍是普通层级的文档窗口。
    window.styleMask = window.styleMask | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    window.contentMinSize = NSMakeSize(minWidth, minHeight);
    window.collectionBehavior = NSWindowCollectionBehaviorManaged | NSWindowCollectionBehaviorParticipatesInCycle |
                                NSWindowCollectionBehaviorFullScreenPrimary;
    window.hasShadow = YES;
    window.excludedFromWindowsMenu = NO;
    // DWMWCP_ROUND
    msimeui::mac::SetHostCornerRadius(hwnd, 10.0f);
}

void SetWindowDarkAppearance(HWND hwnd, bool dark)
{
    NSAppearance *appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    NSApp.appearance = appearance;
    if (NSWindow *window = WindowOf(hwnd))
        window.appearance = appearance;
}

bool IsWindowMinimized(HWND hwnd)
{
    NSWindow *window = WindowOf(hwnd);
    return window && window.miniaturized;
}

bool IsWindowZoomed(HWND hwnd)
{
    NSWindow *window = WindowOf(hwnd);
    if (!window)
        return false;
    // 无边框窗口的 isZoomed 不可靠：按是否铺满所在屏的可见区域判断。
    NSScreen *screen = window.screen ?: NSScreen.mainScreen;
    return screen && NSEqualRects(window.frame, screen.visibleFrame);
}

void MinimizeWindow(HWND hwnd)
{
    [WindowOf(hwnd) miniaturize:nil];
}

void ToggleZoomWindow(HWND hwnd)
{
    NSWindow *window = WindowOf(hwnd);
    if (!window)
        return;
    static NSRect restore = NSZeroRect;
    NSScreen *screen = window.screen ?: NSScreen.mainScreen;
    if (!screen)
        return;
    if (IsWindowZoomed(hwnd))
    {
        if (!NSIsEmptyRect(restore))
            [window setFrame:restore display:YES animate:YES];
    }
    else
    {
        restore = window.frame;
        [window setFrame:screen.visibleFrame display:YES animate:YES];
    }
}

void ActivateWindow(HWND hwnd)
{
    NSWindow *window = WindowOf(hwnd);
    if (!window)
        return;
    if (window.miniaturized)
        [window deminiaturize:nil];
    if (@available(macOS 14.0, *))
        [NSApp activate];
    else
        [NSApp activateIgnoringOtherApps:YES];
    [window makeKeyAndOrderFront:nil];
}

void HideWindow(HWND hwnd)
{
    ShowWindow(hwnd, SW_HIDE);
}

void ActivateExistingInstance(bool about)
{
    msime::mac::workspace::PostDistributedNotification(about ? kSettingsAboutNotification
                                                             : kSettingsActivateNotification);
    msime::mac::workspace::ActivateRunningApplication(kSettingsBundleId);
}

void ObserveLauncherNotifications(std::function<void()> activate, std::function<void()> about,
                                  std::function<void()> quit)
{
    msime::mac::workspace::AddDistributedObserver(kSettingsActivateNotification,
                                                  [activate](const std::string &) {
                                                      if (activate)
                                                          activate();
                                                  });
    msime::mac::workspace::AddDistributedObserver(kSettingsAboutNotification, [about](const std::string &) {
        if (about)
            about();
    });
    msime::mac::workspace::AddDistributedObserver(kSettingsQuitNotification, [quit](const std::string &) {
        if (quit)
            quit();
    });
}
} // namespace settings_mac
