// window 模块的 macOS 平台胶水，接口见 window_platform_mac.h。
#define BOOL MSIME_WIN_BOOL
#include <windows.h>
#undef BOOL

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

#define BOOL MSIME_WIN_BOOL
#include "window/mac/window_platform_mac.h"
#include "msimeui/mac/HostWindow.h"
#undef BOOL

#include "platform/mac/screen_coords.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include <fmt/xchar.h>

namespace
{
RECT ToRect(const msime::mac::ScreenRect &r)
{
    return RECT{static_cast<LONG>(std::lround(r.x)), static_cast<LONG>(std::lround(r.y)),
                static_cast<LONG>(std::lround(r.x + r.width)), static_cast<LONG>(std::lround(r.y + r.height))};
}

long long DistanceSquaredToRect(POINT pt, const RECT &r)
{
    const long long dx = pt.x < r.left ? r.left - pt.x : (pt.x >= r.right ? pt.x - r.right + 1 : 0);
    const long long dy = pt.y < r.top ? r.top - pt.y : (pt.y >= r.bottom ? pt.y - r.bottom + 1 : 0);
    return dx * dx + dy * dy;
}

int NearestScreenIndex(POINT pt, const std::vector<msime::mac::ScreenRect> &frames)
{
    int best = -1;
    long long bestDistance = 0;
    for (size_t i = 0; i < frames.size(); ++i)
    {
        const long long d = DistanceSquaredToRect(pt, ToRect(frames[i]));
        if (best < 0 || d < bestDistance)
        {
            best = static_cast<int>(i);
            bestDistance = d;
        }
    }
    return best;
}

bool AreasAt(int index, RECT *frame, RECT *work)
{
    const std::vector<msime::mac::ScreenRect> frames = msime::mac::AllScreenRects(false);
    const std::vector<msime::mac::ScreenRect> works = msime::mac::AllScreenRects(true);
    if (index < 0 || index >= static_cast<int>(frames.size()))
        return false;
    if (frame)
        *frame = ToRect(frames[static_cast<size_t>(index)]);
    if (work)
        *work = index < static_cast<int>(works.size()) ? ToRect(works[static_cast<size_t>(index)])
                                                       : ToRect(frames[static_cast<size_t>(index)]);
    return true;
}

struct HostCloakState
{
    bool cloaked = false;
    float baseAlpha = 1.0f;
    bool baseIgnoresMouse = false;
};
std::map<HWND, HostCloakState> &CloakStates()
{
    static std::map<HWND, HostCloakState> states;
    return states;
}

void ApplyCloak(HWND hwnd, const HostCloakState &state)
{
    msimeui::mac::SetHostAlpha(hwnd, state.cloaked ? 0.0f : state.baseAlpha);
    msimeui::mac::SetHostIgnoresMouseEvents(hwnd, state.cloaked || state.baseIgnoresMouse);
}

// 前台 app 最前面的普通层窗口（CGWindowList 的顺序是从前到后）。
bool FrontmostLayerZeroWindow(pid_t pid, CGWindowID *windowId, CGRect *bounds)
{
    if (pid <= 0)
        return false;
    CFArrayRef list =
        CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!list)
        return false;
    bool found = false;
    const CFIndex count = CFArrayGetCount(list);
    for (CFIndex i = 0; i < count && !found; ++i)
    {
        NSDictionary *info = (__bridge NSDictionary *)CFArrayGetValueAtIndex(list, i);
        if ([info[(__bridge NSString *)kCGWindowOwnerPID] intValue] != pid ||
            [info[(__bridge NSString *)kCGWindowLayer] intValue] != 0)
            continue;
        CGRect rect{};
        if (!CGRectMakeWithDictionaryRepresentation(
                (__bridge CFDictionaryRef)info[(__bridge NSString *)kCGWindowBounds], &rect) ||
            rect.size.width < 2 || rect.size.height < 2)
            continue;
        if (windowId)
            *windowId = [info[(__bridge NSString *)kCGWindowNumber] unsignedIntValue];
        if (bounds)
            *bounds = rect; // CGWindowList 的坐标本来就是左上原点
        found = true;
    }
    CFRelease(list);
    return found;
}

id g_foregroundObserver = nil;
id g_appearanceObserver = nil;
id g_displayObserver = nil;
id g_mouseMonitor = nil;

// ---- 全局按键 ----
CFMachPortRef g_keyTap = nullptr;
CFRunLoopSourceRef g_keyTapSource = nullptr;
std::function<bool(const WindowPlatform::GlobalKeyEvent &)> g_keyHandler;

UINT VirtualKeyFromMacKeyCode(CGKeyCode code)
{
    static const std::map<CGKeyCode, UINT> table = {
        {kVK_ANSI_A, 'A'}, {kVK_ANSI_B, 'B'}, {kVK_ANSI_C, 'C'}, {kVK_ANSI_D, 'D'}, {kVK_ANSI_E, 'E'},
        {kVK_ANSI_F, 'F'}, {kVK_ANSI_G, 'G'}, {kVK_ANSI_H, 'H'}, {kVK_ANSI_I, 'I'}, {kVK_ANSI_J, 'J'},
        {kVK_ANSI_K, 'K'}, {kVK_ANSI_L, 'L'}, {kVK_ANSI_M, 'M'}, {kVK_ANSI_N, 'N'}, {kVK_ANSI_O, 'O'},
        {kVK_ANSI_P, 'P'}, {kVK_ANSI_Q, 'Q'}, {kVK_ANSI_R, 'R'}, {kVK_ANSI_S, 'S'}, {kVK_ANSI_T, 'T'},
        {kVK_ANSI_U, 'U'}, {kVK_ANSI_V, 'V'}, {kVK_ANSI_W, 'W'}, {kVK_ANSI_X, 'X'}, {kVK_ANSI_Y, 'Y'},
        {kVK_ANSI_Z, 'Z'}, {kVK_ANSI_0, '0'}, {kVK_ANSI_1, '1'}, {kVK_ANSI_2, '2'}, {kVK_ANSI_3, '3'},
        {kVK_ANSI_4, '4'}, {kVK_ANSI_5, '5'}, {kVK_ANSI_6, '6'}, {kVK_ANSI_7, '7'}, {kVK_ANSI_8, '8'},
        {kVK_ANSI_9, '9'}, {kVK_CapsLock, VK_CAPITAL},
    };
    const auto it = table.find(code);
    return it == table.end() ? 0 : it->second;
}

CGEventRef KeyTapCallback(CGEventTapProxy, CGEventType type, CGEventRef event, void *)
{
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput)
    {
        if (g_keyTap)
            CGEventTapEnable(g_keyTap, true);
        return event;
    }
    if (!g_keyHandler || (type != kCGEventKeyDown && type != kCGEventKeyUp))
        return event;
    const UINT vk = VirtualKeyFromMacKeyCode(static_cast<CGKeyCode>(CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode)));
    if (vk == 0)
        return event;
    const CGEventFlags flags = CGEventGetFlags(event);
    WindowPlatform::GlobalKeyEvent key;
    key.vk = vk;
    key.keyDown = type == kCGEventKeyDown;
    key.ctrl = (flags & kCGEventFlagMaskControl) != 0;
    key.alt = (flags & kCGEventFlagMaskAlternate) != 0;
    key.shift = (flags & kCGEventFlagMaskShift) != 0;
    key.win = (flags & kCGEventFlagMaskCommand) != 0;
    return g_keyHandler(key) ? nullptr : event;
}

// AX 属性读取的小工具。
CFTypeRef CopyAttribute(AXUIElementRef element, CFStringRef attribute)
{
    CFTypeRef value = nullptr;
    if (AXUIElementCopyAttributeValue(element, attribute, &value) != kAXErrorSuccess)
        return nullptr;
    return value;
}
} // namespace

namespace WindowPlatform
{
bool ShouldReduceTransparency()
{
    return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency;
}

bool ScreenAreasForPoint(POINT pt, RECT *frame, RECT *work)
{
    return AreasAt(NearestScreenIndex(pt, msime::mac::AllScreenRects(false)), frame, work);
}

bool ScreenAreasForRect(const RECT &rect, RECT *frame, RECT *work)
{
    const std::vector<msime::mac::ScreenRect> frames = msime::mac::AllScreenRects(false);
    int best = -1;
    long long bestArea = 0;
    for (size_t i = 0; i < frames.size(); ++i)
    {
        const RECT r = ToRect(frames[i]);
        const long long w = std::min(rect.right, r.right) - std::max(rect.left, r.left);
        const long long h = std::min(rect.bottom, r.bottom) - std::max(rect.top, r.top);
        if (w > 0 && h > 0 && w * h > bestArea)
        {
            bestArea = w * h;
            best = static_cast<int>(i);
        }
    }
    if (best < 0)
        best = NearestScreenIndex(POINT{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2}, frames);
    return AreasAt(best, frame, work);
}

int ScreenIndexForPoint(POINT pt)
{
    return NearestScreenIndex(pt, msime::mac::AllScreenRects(false));
}

bool IsRectOnAnyScreen(const RECT &rect)
{
    for (const msime::mac::ScreenRect &screen : msime::mac::AllScreenRects(false))
    {
        const RECT r = ToRect(screen);
        if (std::min(rect.right, r.right) > std::max(rect.left, r.left) &&
            std::min(rect.bottom, r.bottom) > std::max(rect.top, r.top))
            return true;
    }
    return false;
}

bool FrontmostWindowScreenAreas(RECT *frame, RECT *work)
{
    CGRect bounds{};
    if (FrontmostLayerZeroWindow(FrontmostApplicationPid(), nullptr, &bounds))
    {
        const RECT rect{static_cast<LONG>(bounds.origin.x), static_cast<LONG>(bounds.origin.y),
                        static_cast<LONG>(bounds.origin.x + bounds.size.width),
                        static_cast<LONG>(bounds.origin.y + bounds.size.height)};
        return ScreenAreasForRect(rect, frame, work);
    }
    return AreasAt(0, frame, work);
}

std::int32_t FrontmostApplicationPid()
{
    NSRunningApplication *app = NSWorkspace.sharedWorkspace.frontmostApplication;
    return app ? app.processIdentifier : 0;
}

std::string FrontmostApplicationBundleId()
{
    NSRunningApplication *app = NSWorkspace.sharedWorkspace.frontmostApplication;
    NSString *bundleId = app.bundleIdentifier;
    return bundleId ? std::string(bundleId.UTF8String) : std::string();
}

std::uint64_t FrontmostWindowToken()
{
    // 工具栏每 500ms 轮询一次。取全部窗口的详细信息很贵，先只取窗口号列表（从前到后）；顺序和前台 app 都没变，
    // 最前面的窗口就没变。只在主线程调用。
    static pid_t cachedPid = -1;
    static CGWindowID cachedWindow = 0;
    static std::vector<CGWindowID> cachedOrder;

    const pid_t pid = FrontmostApplicationPid();
    std::vector<CGWindowID> order;
    if (CFArrayRef ids = CGWindowListCreate(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
                                            kCGNullWindowID))
    {
        const CFIndex count = CFArrayGetCount(ids);
        order.reserve(static_cast<size_t>(count));
        for (CFIndex i = 0; i < count; ++i)
            order.push_back(static_cast<CGWindowID>(reinterpret_cast<uintptr_t>(CFArrayGetValueAtIndex(ids, i))));
        CFRelease(ids);
    }
    if (order.empty() || pid != cachedPid || order != cachedOrder)
    {
        cachedWindow = 0;
        FrontmostLayerZeroWindow(pid, &cachedWindow, nullptr);
        cachedPid = pid;
        cachedOrder = std::move(order);
    }
    const CGWindowID windowId = cachedWindow;
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(pid)) << 32) | windowId;
}

void SetHostCloaked(HWND hwnd, bool cloaked)
{
    if (!hwnd)
        return;
    HostCloakState &state = CloakStates()[hwnd];
    state.cloaked = cloaked;
    ApplyCloak(hwnd, state);
}

bool IsHostCloaked(HWND hwnd)
{
    const auto it = CloakStates().find(hwnd);
    return it != CloakStates().end() && it->second.cloaked;
}

void SetHostBaseAlpha(HWND hwnd, std::uint8_t alpha)
{
    if (!hwnd)
        return;
    HostCloakState &state = CloakStates()[hwnd];
    state.baseAlpha = alpha / 255.0f;
    ApplyCloak(hwnd, state);
}

void SetHostBaseIgnoresMouse(HWND hwnd, bool ignore)
{
    if (!hwnd)
        return;
    HostCloakState &state = CloakStates()[hwnd];
    state.baseIgnoresMouse = ignore;
    ApplyCloak(hwnd, state);
}

void PaintHostNow(HWND hwnd)
{
    if (!hwnd)
        return;
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);
}

bool TakeLegacyFloatingToolbarFrame(HWND hwnd)
{
    // 位置现在记在配置 general.floating_toolbar_position（与参考实现一致）。测试工具不读写用户偏好。
    if (![NSBundle.mainBundle.bundleIdentifier isEqualToString:@"com.metasequoiaime.inputmethod.MetasequoiaIME"])
        return false;
    NSWindow *window = (__bridge NSWindow *)msimeui::mac::GetNSWindow(hwnd);
    if (!window)
        return false;
    const NSSize size = window.frame.size;
    // 非缩放面板需要 force 才能恢复。旧皮肤的宽高不能覆盖新布局。
    const bool restored = [window setFrameUsingName:@"FloatingToolbar" force:YES];
    if (restored)
    {
        const NSRect saved = window.frame;
        [window setFrame:NSMakeRect(NSMinX(saved), NSMaxY(saved) - size.height, size.width, size.height) display:NO];
    }
    [NSWindow removeFrameUsingName:@"FloatingToolbar"];
    return restored;
}

void ConfigureImeHostPanel(HWND hwnd, bool shadow)
{
    NSWindow *window = (__bridge NSWindow *)msimeui::mac::GetNSWindow(hwnd);
    if (!window)
        return;
    // 候选窗、工具栏、菜单自己画阴影（皮肤决定），系统阴影只给需要的宿主。
    window.hasShadow = shadow ? YES : NO;
    window.opaque = NO;
    window.backgroundColor = NSColor.clearColor;
    window.level = NSPopUpMenuWindowLevel;
    window.hidesOnDeactivate = NO;
    window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                NSWindowCollectionBehaviorFullScreenAuxiliary |
                                NSWindowCollectionBehaviorStationary | NSWindowCollectionBehaviorIgnoresCycle;
    window.animationBehavior = NSWindowAnimationBehaviorNone;
}

bool IsHostOnScreen(HWND hwnd)
{
    if (!hwnd || IsHostCloaked(hwnd) || !IsWindowVisible(hwnd))
        return false;
    RECT rect{};
    return GetWindowRect(hwnd, &rect) && IsRectOnAnyScreen(rect);
}

void StartForegroundObserver(std::function<void()> onForegroundChanged)
{
    StopForegroundObserver();
    auto callback = std::make_shared<std::function<void()>>(std::move(onForegroundChanged));
    g_foregroundObserver = [NSWorkspace.sharedWorkspace.notificationCenter
        addObserverForName:NSWorkspaceDidActivateApplicationNotification
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification *) {
                  if (*callback)
                      (*callback)();
                }];
}

void StopForegroundObserver()
{
    if (g_foregroundObserver)
    {
        [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:g_foregroundObserver];
        g_foregroundObserver = nil;
    }
}

void StartSystemObservers(std::function<void()> onAppearanceChanged, std::function<void()> onDisplayChanged)
{
    StopSystemObservers();
    auto appearance = std::make_shared<std::function<void()>>(std::move(onAppearanceChanged));
    auto display = std::make_shared<std::function<void()>>(std::move(onDisplayChanged));
    g_appearanceObserver = [NSDistributedNotificationCenter.defaultCenter
        addObserverForName:@"AppleInterfaceThemeChangedNotification"
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification *) {
                  if (*appearance)
                      (*appearance)();
                }];
    g_displayObserver = [NSNotificationCenter.defaultCenter
        addObserverForName:NSApplicationDidChangeScreenParametersNotification
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification *) {
                  if (*display)
                      (*display)();
                }];
}

void StopSystemObservers()
{
    if (g_appearanceObserver)
    {
        [NSDistributedNotificationCenter.defaultCenter removeObserver:g_appearanceObserver];
        g_appearanceObserver = nil;
    }
    if (g_displayObserver)
    {
        [NSNotificationCenter.defaultCenter removeObserver:g_displayObserver];
        g_displayObserver = nil;
    }
}

void StartGlobalMouseDownMonitor(std::function<void(POINT)> onMouseDown)
{
    StopGlobalMouseDownMonitor();
    auto callback = std::make_shared<std::function<void(POINT)>>(std::move(onMouseDown));
    g_mouseMonitor = [NSEvent
        addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown |
                                              NSEventMaskOtherMouseDown
                                      handler:^(NSEvent *) {
                                        double x = 0;
                                        double y = 0;
                                        if (!msime::mac::CursorPosition(x, y) || !*callback)
                                            return;
                                        (*callback)(POINT{static_cast<LONG>(std::floor(x)),
                                                          static_cast<LONG>(std::floor(y))});
                                      }];
}

void StopGlobalMouseDownMonitor()
{
    if (g_mouseMonitor)
    {
        [NSEvent removeMonitor:g_mouseMonitor];
        g_mouseMonitor = nil;
    }
}

bool IsGlobalMouseDownMonitorActive()
{
    return g_mouseMonitor != nil;
}

bool StartGlobalKeyTap(std::function<bool(const GlobalKeyEvent &)> onKey)
{
    StopGlobalKeyTap();
    // 不弹授权框：没有辅助功能授权就不装（参考实现的低级键盘钩子不需要权限，macOS 需要）。
    if (!AXIsProcessTrusted())
        return false;
    g_keyHandler = std::move(onKey);
    const CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp);
    g_keyTap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask,
                                KeyTapCallback, nullptr);
    if (!g_keyTap)
    {
        g_keyHandler = nullptr;
        return false;
    }
    g_keyTapSource = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, g_keyTap, 0);
    if (!g_keyTapSource)
    {
        CFMachPortInvalidate(g_keyTap);
        CFRelease(g_keyTap);
        g_keyTap = nullptr;
        g_keyHandler = nullptr;
        return false;
    }
    CFRunLoopAddSource(CFRunLoopGetMain(), g_keyTapSource, kCFRunLoopCommonModes);
    CGEventTapEnable(g_keyTap, true);
    return true;
}

void StopGlobalKeyTap()
{
    if (g_keyTapSource)
    {
        CFRunLoopRemoveSource(CFRunLoopGetMain(), g_keyTapSource, kCFRunLoopCommonModes);
        CFRelease(g_keyTapSource);
        g_keyTapSource = nullptr;
    }
    if (g_keyTap)
    {
        CGEventTapEnable(g_keyTap, false);
        CFMachPortInvalidate(g_keyTap);
        CFRelease(g_keyTap);
        g_keyTap = nullptr;
    }
    g_keyHandler = nullptr;
}

bool IsGlobalKeyTapActive()
{
    return g_keyTap != nullptr;
}

bool IsCapsLockOn()
{
    return (CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) & kCGEventFlagMaskAlphaShift) != 0;
}

bool QueryFocusedCaretRect(std::int32_t pid, RECT *caretRect, std::wstring *trace)
{
    auto note = [trace](const std::wstring &step) {
        if (trace)
        {
            if (!trace->empty())
                *trace += L' ';
            *trace += step;
        }
    };
    if (pid <= 0)
    {
        note(L"ax:no-pid");
        return false;
    }
    if (!AXIsProcessTrusted())
    {
        note(L"ax:not-trusted");
        return false;
    }
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (!app)
    {
        note(L"ax:no-app");
        return false;
    }
    AXUIElementSetMessagingTimeout(app, 0.25f);
    bool ok = false;
    CFTypeRef focused = CopyAttribute(app, kAXFocusedUIElementAttribute);
    if (!focused || CFGetTypeID(focused) != AXUIElementGetTypeID())
    {
        note(L"ax:no-focus");
    }
    else
    {
        AXUIElementRef element = static_cast<AXUIElementRef>(focused);
        CFTypeRef range = CopyAttribute(element, kAXSelectedTextRangeAttribute);
        if (!range)
        {
            note(L"ax:no-selection");
        }
        else
        {
            CFTypeRef boundsValue = nullptr;
            const AXError error = AXUIElementCopyParameterizedAttributeValue(
                element, kAXBoundsForRangeParameterizedAttribute, range, &boundsValue);
            CGRect bounds{};
            if (error == kAXErrorSuccess && boundsValue &&
                AXValueGetValue(static_cast<AXValueRef>(boundsValue), kAXValueTypeCGRect, &bounds) &&
                bounds.size.height > 0)
            {
                // AX 的坐标是左上原点的全局坐标，与本进程的屏幕坐标一致。
                caretRect->left = static_cast<LONG>(std::lround(bounds.origin.x));
                caretRect->top = static_cast<LONG>(std::lround(bounds.origin.y));
                caretRect->right = static_cast<LONG>(std::lround(bounds.origin.x + std::max<CGFloat>(bounds.size.width, 1)));
                caretRect->bottom = static_cast<LONG>(std::lround(bounds.origin.y + bounds.size.height));
                note(fmt::format(L"ax:bounds=({},{},{}x{})", caretRect->left, caretRect->top,
                                 caretRect->right - caretRect->left, caretRect->bottom - caretRect->top));
                ok = true;
            }
            else
            {
                note(fmt::format(L"ax:bounds-failed({})", static_cast<int>(error)));
            }
            if (boundsValue)
                CFRelease(boundsValue);
            CFRelease(range);
        }
    }
    if (focused)
        CFRelease(focused);
    CFRelease(app);
    return ok;
}
} // namespace WindowPlatform
