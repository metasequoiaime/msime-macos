// msimeui 的宿主窗口（HWND）在 AppKit 上的实现，以及 msime_win_ui.h 里作用于这些窗口的 Win32 函数。
//
// HWND 指向 HostWindowImpl。视图把 AppKit 事件翻译成 Win32 消息交给窗口过程（WNDPROC），绘制在 drawRect:
// 里以 WM_PAINT 的形式进行：这期间 apple::GetHostSurface 返回 AppKit 给的 CGContext，Quartz 的窗口渲染目标就画在它上面。
#include "WinPrelude.h"

#define BOOL MSIME_WIN_BOOL
#include "msimeui/mac/HostWindow.h"

#include "../apple/apple_internal.h"
#include "HostInternal.h"
#include "screen_coords.h"
#include "string_convert.h"
#undef BOOL

#import <Carbon/Carbon.h>
#import <QuartzCore/QuartzCore.h>
#include <mach-o/dyld.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <unordered_map>

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
#define MSIME_HAS_GLASS_SDK 1
#endif

using msimeui::mac::Range16;
using msimeui::mac::TextInputTarget;

@class MsimeHostView;

namespace
{
constexpr uint32_t kHostMagic = 0x4D534857; // 'MSHW'
constexpr uint32_t kRegionMagic = 0x4D535247; // 'MSRG'

struct HostWindowImpl
{
    uint32_t magic = kHostMagic;
    NSWindow *window = nil;
    MsimeHostView *view = nil;
    NSView *container = nil;
    NSVisualEffectView *backdrop = nil;
    NSView *glass = nil; // NSGlassEffectView（macOS 26）
    WNDPROC proc = nullptr;
    LONG_PTR userData = 0;
    DWORD style = 0;
    DWORD exStyle = 0;
    bool canBecomeKey = true;
    bool destroyed = false;
    bool trackLeave = false;
    bool mouseInside = false;
    bool manualCaptionDrag = false;
    bool captionDragging = false;
    NSPoint captionOffset{};
    bool painting = false;
    CGContextRef paintContext = nullptr;
    std::map<UINT_PTR, NSTimer *> timers;
    std::vector<RECT> region;
    bool hasRegion = false;
    std::vector<RECT> hitRects;
    HWND shadow = nullptr;
    bool shadowVisible = false;
    float shadowOpacity = 1.0f;
    TextInputTarget *textInput = nullptr;
    float cornerRadius = 0.0f;
};

struct RegionImpl
{
    uint32_t magic = kRegionMagic;
    std::vector<RECT> rects;
};

std::set<HostWindowImpl *> &LiveWindows()
{
    // Global panels can be constructed before their first host window. Keep the
    // registry valid through their destructors, including timer cancellation.
    static auto *const windows = new std::set<HostWindowImpl *>;
    return *windows;
}

std::set<RegionImpl *> &LiveRegions()
{
    static auto *const regions = new std::set<RegionImpl *>;
    return *regions;
}

HostWindowImpl *Impl(HWND hwnd)
{
    auto *impl = reinterpret_cast<HostWindowImpl *>(hwnd);
    if (!impl || !LiveWindows().count(impl) || impl->destroyed)
    {
        return nullptr;
    }
    return impl;
}

HWND HandleOf(HostWindowImpl *impl)
{
    return reinterpret_cast<HWND>(impl);
}

LRESULT Send(HostWindowImpl *impl, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (!impl || impl->destroyed)
    {
        return 0;
    }
    if (impl->proc)
    {
        return impl->proc(HandleOf(impl), message, wParam, lParam);
    }
    return DefWindowProcW(HandleOf(impl), message, wParam, lParam);
}

HWND g_capture = nullptr;
// Win32 的 GetKeyState 反映的是“正在处理的这条消息”产生时的按键状态；派发一个 NSEvent 期间用它的修饰键。
bool g_hasEventFlags = false;
NSEventModifierFlags g_eventFlags = 0;

struct EventScope
{
    bool savedHas;
    NSEventModifierFlags savedFlags;
    explicit EventScope(NSEvent *event) : savedHas(g_hasEventFlags), savedFlags(g_eventFlags)
    {
        if (event)
        {
            g_hasEventFlags = true;
            g_eventFlags = event.modifierFlags;
        }
    }
    ~EventScope()
    {
        g_hasEventFlags = savedHas;
        g_eventFlags = savedFlags;
    }
};
int g_quitCode = 0;
HCURSOR g_cursor = nullptr;
std::unordered_map<int, bool> g_keyDown;
UINT_PTR g_nextThreadTimerId = 0x7F00;

double PrimaryHeight()
{
    return msime::mac::PrimaryScreenHeight();
}

// 左上原点的全局坐标 ↔ Cocoa 屏幕坐标
NSRect ToCocoaFrame(double x, double y, double width, double height)
{
    return NSMakeRect(x, PrimaryHeight() - y - height, width, height);
}

RECT FromCocoaFrame(NSRect frame)
{
    const double top = PrimaryHeight() - NSMaxY(frame);
    RECT rect;
    rect.left = static_cast<LONG>(std::lround(NSMinX(frame)));
    rect.top = static_cast<LONG>(std::lround(top));
    rect.right = static_cast<LONG>(std::lround(NSMaxX(frame)));
    rect.bottom = static_cast<LONG>(std::lround(top + NSHeight(frame)));
    return rect;
}

WPARAM MouseKeyState(NSEventModifierFlags flags)
{
    WPARAM state = 0;
    const NSUInteger buttons = [NSEvent pressedMouseButtons];
    if (buttons & 1)
        state |= MK_LBUTTON;
    if (buttons & 2)
        state |= MK_RBUTTON;
    if (buttons & 4)
        state |= MK_MBUTTON;
    if (flags & NSEventModifierFlagShift)
        state |= MK_SHIFT;
    if (flags & (NSEventModifierFlagControl | NSEventModifierFlagCommand))
        state |= MK_CONTROL;
    return state;
}

LPARAM PointParam(LONG x, LONG y)
{
    return MAKELPARAM(static_cast<WORD>(static_cast<SHORT>(x)), static_cast<WORD>(static_cast<SHORT>(y)));
}

// kVK_* → VK_*（数值与 Win32 一致）
UINT VirtualKeyFromKeyCode(unsigned short keyCode)
{
    switch (keyCode)
    {
    case kVK_ANSI_A: return 'A';
    case kVK_ANSI_B: return 'B';
    case kVK_ANSI_C: return 'C';
    case kVK_ANSI_D: return 'D';
    case kVK_ANSI_E: return 'E';
    case kVK_ANSI_F: return 'F';
    case kVK_ANSI_G: return 'G';
    case kVK_ANSI_H: return 'H';
    case kVK_ANSI_I: return 'I';
    case kVK_ANSI_J: return 'J';
    case kVK_ANSI_K: return 'K';
    case kVK_ANSI_L: return 'L';
    case kVK_ANSI_M: return 'M';
    case kVK_ANSI_N: return 'N';
    case kVK_ANSI_O: return 'O';
    case kVK_ANSI_P: return 'P';
    case kVK_ANSI_Q: return 'Q';
    case kVK_ANSI_R: return 'R';
    case kVK_ANSI_S: return 'S';
    case kVK_ANSI_T: return 'T';
    case kVK_ANSI_U: return 'U';
    case kVK_ANSI_V: return 'V';
    case kVK_ANSI_W: return 'W';
    case kVK_ANSI_X: return 'X';
    case kVK_ANSI_Y: return 'Y';
    case kVK_ANSI_Z: return 'Z';
    case kVK_ANSI_0: return '0';
    case kVK_ANSI_1: return '1';
    case kVK_ANSI_2: return '2';
    case kVK_ANSI_3: return '3';
    case kVK_ANSI_4: return '4';
    case kVK_ANSI_5: return '5';
    case kVK_ANSI_6: return '6';
    case kVK_ANSI_7: return '7';
    case kVK_ANSI_8: return '8';
    case kVK_ANSI_9: return '9';
    case kVK_ANSI_Equal: return VK_OEM_PLUS;
    case kVK_ANSI_Minus: return VK_OEM_MINUS;
    case kVK_ANSI_RightBracket: return VK_OEM_6;
    case kVK_ANSI_LeftBracket: return VK_OEM_4;
    case kVK_ANSI_Quote: return VK_OEM_7;
    case kVK_ANSI_Semicolon: return VK_OEM_1;
    case kVK_ANSI_Backslash: return VK_OEM_5;
    case kVK_ANSI_Comma: return VK_OEM_COMMA;
    case kVK_ANSI_Slash: return VK_OEM_2;
    case kVK_ANSI_Period: return VK_OEM_PERIOD;
    case kVK_ANSI_Grave: return VK_OEM_3;
    case kVK_ISO_Section: return VK_OEM_102;
    case kVK_Return: return VK_RETURN;
    case kVK_ANSI_KeypadEnter: return VK_RETURN;
    case kVK_Tab: return VK_TAB;
    case kVK_Space: return VK_SPACE;
    case kVK_Delete: return VK_BACK;
    case kVK_ForwardDelete: return VK_DELETE;
    case kVK_Escape: return VK_ESCAPE;
    case kVK_Command: return VK_LWIN;
    case kVK_RightCommand: return VK_RWIN;
    case kVK_Shift: return VK_SHIFT;
    case kVK_RightShift: return VK_SHIFT;
    case kVK_CapsLock: return VK_CAPITAL;
    case kVK_Option: return VK_MENU;
    case kVK_RightOption: return VK_MENU;
    case kVK_Control: return VK_CONTROL;
    case kVK_RightControl: return VK_CONTROL;
    case kVK_Home: return VK_HOME;
    case kVK_End: return VK_END;
    case kVK_PageUp: return VK_PRIOR;
    case kVK_PageDown: return VK_NEXT;
    case kVK_LeftArrow: return VK_LEFT;
    case kVK_RightArrow: return VK_RIGHT;
    case kVK_UpArrow: return VK_UP;
    case kVK_DownArrow: return VK_DOWN;
    case kVK_Help: return VK_INSERT;
    case kVK_F1: return VK_F1;
    case kVK_F2: return VK_F2;
    case kVK_F3: return VK_F3;
    case kVK_F4: return VK_F4;
    case kVK_F5: return VK_F5;
    case kVK_F6: return VK_F6;
    case kVK_F7: return VK_F7;
    case kVK_F8: return VK_F8;
    case kVK_F9: return VK_F9;
    case kVK_F10: return VK_F10;
    case kVK_F11: return VK_F11;
    case kVK_F12: return VK_F12;
    case kVK_F13: return VK_F13;
    case kVK_F14: return VK_F14;
    case kVK_F15: return VK_F15;
    case kVK_F16: return VK_F16;
    case kVK_F17: return VK_F17;
    case kVK_F18: return VK_F18;
    case kVK_F19: return VK_F19;
    case kVK_F20: return VK_F20;
    case kVK_ANSI_Keypad0: return VK_NUMPAD0;
    case kVK_ANSI_Keypad1: return VK_NUMPAD1;
    case kVK_ANSI_Keypad2: return VK_NUMPAD2;
    case kVK_ANSI_Keypad3: return VK_NUMPAD3;
    case kVK_ANSI_Keypad4: return VK_NUMPAD4;
    case kVK_ANSI_Keypad5: return VK_NUMPAD5;
    case kVK_ANSI_Keypad6: return VK_NUMPAD6;
    case kVK_ANSI_Keypad7: return VK_NUMPAD7;
    case kVK_ANSI_Keypad8: return VK_NUMPAD8;
    case kVK_ANSI_Keypad9: return VK_NUMPAD9;
    case kVK_ANSI_KeypadDecimal: return VK_DECIMAL;
    case kVK_ANSI_KeypadMultiply: return VK_MULTIPLY;
    case kVK_ANSI_KeypadPlus: return VK_ADD;
    case kVK_ANSI_KeypadMinus: return VK_SUBTRACT;
    case kVK_ANSI_KeypadDivide: return VK_DIVIDE;
    case kVK_ANSI_KeypadClear: return VK_CLEAR;
    case kVK_JIS_Eisu: return VK_NONCONVERT;
    case kVK_JIS_Kana: return VK_KANA;
    default: return 0;
    }
}

int KeyCodeFromVirtualKey(int vk)
{
    static const std::unordered_map<int, int> table = [] {
        std::unordered_map<int, int> map;
        for (int code = 0; code < 128; ++code)
        {
            const UINT key = VirtualKeyFromKeyCode(static_cast<unsigned short>(code));
            if (key && !map.count(static_cast<int>(key)))
            {
                map[static_cast<int>(key)] = code;
            }
        }
        return map;
    }();
    const auto found = table.find(vk);
    return found == table.end() ? -1 : found->second;
}

// 不产生文字的键：没有组合串时直接按 WM_KEYDOWN 发，不经过输入法。
bool IsNonCharacterKey(UINT vk)
{
    switch (vk)
    {
    case VK_RETURN:
    case VK_TAB:
    case VK_BACK:
    case VK_DELETE:
    case VK_ESCAPE:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_INSERT:
        return true;
    default:
        return vk >= VK_F1 && vk <= VK_F20;
    }
}

// Win32 的 TranslateMessage 为这些键生成的控制字符
wchar_t ControlCharacterForKey(UINT vk)
{
    switch (vk)
    {
    case VK_RETURN:
        return L'\r';
    case VK_TAB:
        return L'\t';
    case VK_BACK:
        return L'\b';
    case VK_ESCAPE:
        return 0x1B;
    default:
        return 0;
    }
}

LPARAM KeyParam(NSEvent *event, bool up)
{
    LPARAM value = 1;
    value |= static_cast<LPARAM>(event.keyCode & 0xFF) << 16;
    if (up)
    {
        value |= (static_cast<LPARAM>(1) << 30) | (static_cast<LPARAM>(1) << 31);
    }
    else if (event.isARepeat)
    {
        value |= static_cast<LPARAM>(1) << 30;
    }
    return value;
}

NSCursor *CursorFor(HCURSOR cursor)
{
    switch (static_cast<int>(reinterpret_cast<uintptr_t>(cursor)))
    {
    case 32513:
        return [NSCursor IBeamCursor];
    case 32514:
    case 32650:
        return [NSCursor arrowCursor];
    case 32515:
        return [NSCursor crosshairCursor];
    case 32644:
        return [NSCursor resizeLeftRightCursor];
    case 32645:
        return [NSCursor resizeUpDownCursor];
    case 32646:
        return [NSCursor openHandCursor];
    case 32648:
        return [NSCursor operationNotAllowedCursor];
    case 32649:
        return [NSCursor pointingHandCursor];
    default:
        return [NSCursor arrowCursor];
    }
}

std::u16string ToUtf16(NSString *string)
{
    std::u16string result(string.length, u'\0');
    if (!result.empty())
    {
        [string getCharacters:reinterpret_cast<unichar *>(result.data()) range:NSMakeRange(0, string.length)];
    }
    return result;
}

NSString *FromUtf16(const std::u16string &text)
{
    return [NSString stringWithCharacters:reinterpret_cast<const unichar *>(text.data()) length:text.size()];
}

Range16 FromNSRange(NSRange range)
{
    Range16 result;
    if (range.location != NSNotFound)
    {
        result.location = range.location;
        result.length = range.length;
    }
    return result;
}

NSRange ToNSRange(Range16 range)
{
    return range.location == Range16::kNotFound ? NSMakeRange(NSNotFound, 0) : NSMakeRange(range.location, range.length);
}

void ApplyLevel(HostWindowImpl *impl)
{
    if (impl->exStyle & WS_EX_TOPMOST)
    {
        impl->window.level = (impl->exStyle & (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) ? NSPopUpMenuWindowLevel
                                                                                       : NSFloatingWindowLevel;
    }
    else
    {
        impl->window.level = NSNormalWindowLevel;
    }
}

// 让阴影窗口跟上宿主窗口的显示状态、层级与透明度。
void SyncShadowWindow(HostWindowImpl *impl)
{
    HostWindowImpl *shadow = Impl(impl->shadow);
    if (!shadow)
        return;
    NSWindow *window = impl->window;
    NSWindow *below = shadow->window;
    if (!impl->shadowVisible || !window.isVisible)
    {
        // 先解除父子关系，否则 orderOut: 会连带影响宿主窗口的次序。
        if (below.parentWindow)
            [below.parentWindow removeChildWindow:below];
        [below orderOut:nil];
        return;
    }
    below.alphaValue = window.alphaValue * impl->shadowOpacity;
    if (below.parentWindow != window)
        [window addChildWindow:below ordered:NSWindowBelow];
    if (below.level != window.level)
        below.level = window.level;
}
} // namespace

// ---------------------------------------------------------------------------------------------
// NSWindow / NSPanel 子类：key window 资格由宿主决定
// ---------------------------------------------------------------------------------------------
@interface MsimeHostWindow : NSWindow
@property(nonatomic, assign) HostWindowImpl *host;
@end

@implementation MsimeHostWindow
- (BOOL)canBecomeKeyWindow
{
    return self.host && self.host->canBecomeKey;
}
- (BOOL)canBecomeMainWindow
{
    return self.host && self.host->canBecomeKey && !(self.host->exStyle & (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW));
}
@end

// AppKit 未公开的方法：窗口按不按「激活」外观画。
@interface NSWindow (MsimeActiveAppearance)
- (BOOL)_hasActiveAppearance;
@end

#ifdef MSIME_HAS_GLASS_SDK
// 未公开：玻璃的明暗跟不跟背后的画面走。默认（2）时小块玻璃在深色画面上会自己变暗，而文字颜色由皮肤定死，
// 黑字就看不清了；1 固定用 appearance 的明暗。调用前先查有没有这个方法。
@interface NSGlassEffectView (MsimeAdaptiveAppearance)
- (void)set_adaptiveAppearance:(NSInteger)value;
@end
#endif

@interface MsimeHostPanel : NSPanel
@property(nonatomic, assign) HostWindowImpl *host;
@end

@implementation MsimeHostPanel
- (BOOL)canBecomeKeyWindow
{
    return self.host && self.host->canBecomeKey;
}
- (BOOL)canBecomeMainWindow
{
    return NO;
}
// 候选窗、工具栏从不成为 key window，系统会把其中的液态玻璃画成未激活的样子：没有折射和边缘高光，
// 染色也不生效。窗口里有玻璃时一律按激活外观画，
// 不看玻璃此刻是否隐藏：来回变的话，玻璃再显示时状态跟不上。系统以后不再问这个方法时，只是退回未激活的样子。
- (BOOL)_hasActiveAppearance
{
    if (self.host && self.host->glass)
        return YES;
    return [NSPanel instancesRespondToSelector:_cmd] ? [super _hasActiveAppearance] : self.isKeyWindow;
}
@end

// ---------------------------------------------------------------------------------------------
// 视图：事件翻译、绘制、NSTextInputClient
// ---------------------------------------------------------------------------------------------
@interface MsimeHostView : NSView <NSTextInputClient>
@property(nonatomic, assign) HostWindowImpl *host;
@end

@implementation MsimeHostView
{
    NSTrackingArea *_tracking;
    NSEvent *_currentKeyEvent;
    bool _keyDownSent;
    bool _textHandled;
    double _wheelRemainder;
}

- (BOOL)isFlipped
{
    return YES;
}
- (BOOL)isOpaque
{
    return NO;
}
- (BOOL)acceptsFirstResponder
{
    return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)event
{
    return YES;
}
- (BOOL)wantsUpdateLayer
{
    return NO;
}

- (void)updateTrackingAreas
{
    if (_tracking)
    {
        [self removeTrackingArea:_tracking];
    }
    _tracking = [[NSTrackingArea alloc]
        initWithRect:NSZeroRect
             options:NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved | NSTrackingActiveAlways |
                     NSTrackingInVisibleRect | NSTrackingCursorUpdate
               owner:self
            userInfo:nil];
    [self addTrackingArea:_tracking];
    [super updateTrackingAreas];
}

- (void)drawRect:(NSRect)dirtyRect
{
    HostWindowImpl *host = self.host;
    if (!host || host->destroyed)
    {
        return;
    }
    CGContextRef context = [NSGraphicsContext currentContext].CGContext;
    CGContextSaveGState(context);
    if (host->hasRegion)
    {
        std::vector<CGRect> rects;
        for (const RECT &r : host->region)
        {
            rects.push_back(CGRectMake(r.left, r.top, r.right - r.left, r.bottom - r.top));
        }
        if (rects.empty())
        {
            CGContextRestoreGState(context);
            return;
        }
        CGContextClipToRects(context, rects.data(), rects.size());
    }
    host->paintContext = context;
    host->painting = true;
    Send(host, WM_PAINT, 0, 0);
    if (LiveWindows().count(host))
    {
        host->painting = false;
        host->paintContext = nullptr;
        if (!host->hitRects.empty())
        {
            // 垫在内容下面，只改变原本全透明的像素。WindowServer 从 alpha 1/255 起就把像素算进窗口。
            CGContextSetBlendMode(context, kCGBlendModeDestinationOver);
            CGContextSetRGBFillColor(context, 0, 0, 0, 1.0 / 255.0);
            for (const RECT &r : host->hitRects)
                CGContextFillRect(context, CGRectMake(r.left, r.top, r.right - r.left, r.bottom - r.top));
        }
    }
    CGContextRestoreGState(context);
}

- (POINT)clientPointForEvent:(NSEvent *)event
{
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    return POINT{static_cast<LONG>(std::floor(point.x)), static_cast<LONG>(std::floor(point.y))};
}

- (POINT)screenPointForEvent:(NSEvent *)event
{
    const NSPoint inWindow = event.locationInWindow;
    const NSPoint screen = event.window ? [event.window convertPointToScreen:inWindow] : inWindow;
    return POINT{static_cast<LONG>(std::floor(screen.x)), static_cast<LONG>(std::floor(PrimaryHeight() - screen.y))};
}

- (bool)sendCursorForPoint:(POINT)point message:(UINT)message
{
    HostWindowImpl *host = self.host;
    if (!host)
        return false;
    (void)point;
    Send(host, WM_SETCURSOR, reinterpret_cast<WPARAM>(HandleOf(host)), MAKELPARAM(HTCLIENT, message));
    return true;
}

- (void)sendMouse:(UINT)message event:(NSEvent *)event
{
    EventScope eventScope(event);
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    const POINT point = [self clientPointForEvent:event];
    Send(host, message, MouseKeyState(event.modifierFlags), PointParam(point.x, point.y));
}

- (void)mouseDown:(NSEvent *)event
{
    EventScope eventScope(event);
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    const bool ctrlClick = (event.modifierFlags & NSEventModifierFlagControl) != 0;
    if (ctrlClick)
    {
        // Control+单击是 macOS 的右键
        [self sendMouse:WM_RBUTTONDOWN event:event];
        return;
    }
    const POINT screen = [self screenPointForEvent:event];
    const LRESULT hit = Send(host, WM_NCHITTEST, 0, PointParam(screen.x, screen.y));
    if (!LiveWindows().count(host))
        return;
    if (hit == HTCAPTION)
    {
        if (host->manualCaptionDrag)
        {
            host->captionOffset = event.locationInWindow;
            host->captionDragging = true;
            Send(host, WM_ENTERSIZEMOVE, 0, 0);
            return;
        }
        [self.window performWindowDragWithEvent:event];
        return;
    }
    if (hit != HTCLIENT && hit != HTNOWHERE && hit != HTTRANSPARENT && hit > 0)
    {
        Send(host, event.clickCount >= 2 && event.clickCount % 2 == 0 ? WM_NCLBUTTONDBLCLK : WM_NCLBUTTONDOWN,
             static_cast<WPARAM>(hit), PointParam(screen.x, screen.y));
        return;
    }
    if (host->exStyle & WS_EX_NOACTIVATE)
    {
        // 非激活窗口：点击不改变焦点（WM_MOUSEACTIVATE 返回 MA_NOACTIVATE 的效果）
    }
    else if (host->canBecomeKey && !self.window.isKeyWindow)
    {
        [self.window makeKeyWindow];
    }
    [self.window makeFirstResponder:self];
    [self sendMouse:(event.clickCount >= 2 && event.clickCount % 2 == 0) ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN
              event:event];
}

- (void)moveCaptionToEvent:(NSEvent *)event
{
    // 每次从全局鼠标位置减去按下时的抓取偏移，跨屏时也不累积舍入误差。
    NSWindow *window = self.window;
    const NSPoint offset = self.host->captionOffset;
    const NSPoint cursor = [window convertPointToScreen:event.locationInWindow];
    [window setFrameOrigin:NSMakePoint(cursor.x - offset.x, cursor.y - offset.y)];
}

- (void)mouseUp:(NSEvent *)event
{
    EventScope eventScope(event);
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    if (host->captionDragging)
    {
        [self moveCaptionToEvent:event];
        if (LiveWindows().count(host))
        {
            host->captionDragging = false;
            Send(host, WM_EXITSIZEMOVE, 0, 0);
        }
        return;
    }
    if (event.modifierFlags & NSEventModifierFlagControl)
    {
        [self sendMouse:WM_RBUTTONUP event:event];
        return;
    }
    const POINT screen = [self screenPointForEvent:event];
    const POINT client = [self clientPointForEvent:event];
    NSRect bounds = self.bounds;
    if (client.x >= 0 && client.y >= 0 && client.x < bounds.size.width && client.y < bounds.size.height)
    {
        const LRESULT hit = Send(host, WM_NCHITTEST, 0, PointParam(screen.x, screen.y));
        if (!LiveWindows().count(host))
            return;
        if (hit != HTCLIENT && hit != HTNOWHERE && hit != HTTRANSPARENT && hit != HTCAPTION && hit > 0)
        {
            Send(host, WM_NCLBUTTONUP, static_cast<WPARAM>(hit), PointParam(screen.x, screen.y));
            return;
        }
    }
    [self sendMouse:WM_LBUTTONUP event:event];
}

- (void)rightMouseDown:(NSEvent *)event
{
    [self sendMouse:WM_RBUTTONDOWN event:event];
}
- (void)rightMouseUp:(NSEvent *)event
{
    [self sendMouse:WM_RBUTTONUP event:event];
}
- (void)otherMouseDown:(NSEvent *)event
{
    if (event.buttonNumber == 2)
        [self sendMouse:WM_MBUTTONDOWN event:event];
}
- (void)otherMouseUp:(NSEvent *)event
{
    if (event.buttonNumber == 2)
        [self sendMouse:WM_MBUTTONUP event:event];
}

- (void)handleMove:(NSEvent *)event
{
    EventScope eventScope(event);
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    host->mouseInside = true;
    const POINT point = [self clientPointForEvent:event];
    [self sendCursorForPoint:point message:WM_MOUSEMOVE];
    if (!LiveWindows().count(host))
        return;
    Send(host, WM_MOUSEMOVE, MouseKeyState(event.modifierFlags), PointParam(point.x, point.y));
}

- (void)mouseMoved:(NSEvent *)event
{
    [self handleMove:event];
}
- (void)mouseDragged:(NSEvent *)event
{
    if (self.host && self.host->captionDragging)
    {
        [self moveCaptionToEvent:event];
        return;
    }
    [self handleMove:event];
}
- (void)rightMouseDragged:(NSEvent *)event
{
    [self handleMove:event];
}
- (void)otherMouseDragged:(NSEvent *)event
{
    [self handleMove:event];
}
- (void)mouseEntered:(NSEvent *)event
{
    [self handleMove:event];
}
- (void)mouseExited:(NSEvent *)event
{
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    host->mouseInside = false;
    // 按住鼠标拖出窗口时 Windows 有捕获，不发 WM_MOUSELEAVE
    if (host->trackLeave && !([NSEvent pressedMouseButtons] & 1 && g_capture == HandleOf(host)))
    {
        host->trackLeave = false;
        Send(host, WM_MOUSELEAVE, 0, 0);
    }
}
- (void)cursorUpdate:(NSEvent *)event
{
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    [self sendCursorForPoint:[self clientPointForEvent:event] message:WM_MOUSEMOVE];
}

- (void)scrollWheel:(NSEvent *)event
{
    EventScope eventScope(event);
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    // 触控板给的是 point（精确滚动）：一格（WHEEL_DELTA）按 100 DIP 折算，和 TextBox / 页面的一格步长一致。
    // 鼠标滚轮给的是行数：一行算一格。
    double delta = event.hasPreciseScrollingDeltas ? event.scrollingDeltaY * WHEEL_DELTA / 100.0
                                                   : event.scrollingDeltaY * WHEEL_DELTA;
    delta += _wheelRemainder;
    const long whole = std::lround(delta);
    _wheelRemainder = delta - static_cast<double>(whole);
    if (whole == 0)
        return;
    const SHORT wheel = static_cast<SHORT>(std::clamp<long>(whole, -32000, 32000));
    const POINT screen = [self screenPointForEvent:event];
    const WPARAM keys = MouseKeyState(event.modifierFlags);
    Send(host, WM_MOUSEWHEEL, MAKEWPARAM(static_cast<WORD>(keys), static_cast<WORD>(wheel)),
         PointParam(screen.x, screen.y));
}

// ---- 键盘 ---------------------------------------------------------------------------------
- (void)sendKeyDown:(NSEvent *)event
{
    EventScope eventScope(event);
    HostWindowImpl *host = self.host;
    const UINT vk = VirtualKeyFromKeyCode(event.keyCode);
    if (!host || !vk)
        return;
    g_keyDown[static_cast<int>(vk)] = true;
    Send(host, WM_KEYDOWN, vk, KeyParam(event, false));
}

- (void)sendCharacters:(NSString *)characters event:(NSEvent *)event
{
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    const std::wstring text = msime::text::Utf16ToWide(ToUtf16(characters));
    for (wchar_t ch : text)
    {
        if (ch >= 0xF700 && ch <= 0xF8FF)
            continue; // NSEvent 的功能键私有区
        if (!LiveWindows().count(host))
            return;
        Send(host, WM_CHAR, static_cast<WPARAM>(ch), event ? KeyParam(event, false) : 1);
    }
}

- (void)keyDown:(NSEvent *)event
{
    EventScope eventScope(event);
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    const UINT vk = VirtualKeyFromKeyCode(event.keyCode);
    const NSEventModifierFlags flags = event.modifierFlags;
    const bool command = (flags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) != 0;
    TextInputTarget *target = host->textInput;
    if (target && !command && !(IsNonCharacterKey(vk) && !target->HasMarkedText()))
    {
        _currentKeyEvent = event;
        _keyDownSent = false;
        _textHandled = false;
        const bool handled = [self.inputContext handleEvent:event];
        _currentKeyEvent = nil;
        if (handled || _textHandled)
        {
            return;
        }
    }
    [self sendKeyDown:event];
    if (!LiveWindows().count(host))
        return;
    if (command)
        return;
    if (const wchar_t control = ControlCharacterForKey(vk))
    {
        Send(host, WM_CHAR, static_cast<WPARAM>(control), KeyParam(event, false));
        return;
    }
    if (!IsNonCharacterKey(vk) && event.characters.length > 0)
    {
        [self sendCharacters:event.characters event:event];
    }
}

- (void)keyUp:(NSEvent *)event
{
    EventScope eventScope(event);
    HostWindowImpl *host = self.host;
    const UINT vk = VirtualKeyFromKeyCode(event.keyCode);
    if (!host || !vk)
        return;
    g_keyDown[static_cast<int>(vk)] = false;
    Send(host, WM_KEYUP, vk, KeyParam(event, true));
}

- (void)flagsChanged:(NSEvent *)event
{
    EventScope eventScope(event);
    HostWindowImpl *host = self.host;
    const UINT vk = VirtualKeyFromKeyCode(event.keyCode);
    if (!host || !vk)
        return;
    NSEventModifierFlags mask = 0;
    switch (vk)
    {
    case VK_SHIFT:
        mask = NSEventModifierFlagShift;
        break;
    case VK_CONTROL:
        mask = NSEventModifierFlagControl;
        break;
    case VK_MENU:
        mask = NSEventModifierFlagOption;
        break;
    case VK_LWIN:
    case VK_RWIN:
        mask = NSEventModifierFlagCommand;
        break;
    case VK_CAPITAL:
        mask = NSEventModifierFlagCapsLock;
        break;
    default:
        return;
    }
    const bool down = (event.modifierFlags & mask) != 0;
    g_keyDown[static_cast<int>(vk)] = down;
    Send(host, down ? WM_KEYDOWN : WM_KEYUP, vk, down ? 1 : static_cast<LPARAM>(0xC0000001u));
}

// Cmd+A/C/X/V/Z 在有菜单栏时会先变成按键等价物；按 Ctrl 快捷键交给窗口。
- (BOOL)performKeyEquivalent:(NSEvent *)event
{
    HostWindowImpl *host = self.host;
    if (!host || self.window.firstResponder != self || !self.window.isKeyWindow)
        return [super performKeyEquivalent:event];
    const NSEventModifierFlags flags =
        event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption);
    if (flags != NSEventModifierFlagCommand)
        return [super performKeyEquivalent:event];
    const UINT vk = VirtualKeyFromKeyCode(event.keyCode);
    if (vk == 'A' || vk == 'C' || vk == 'X' || vk == 'V' || vk == 'Z' || vk == VK_RETURN)
    {
        [self sendKeyDown:event];
        return YES;
    }
    return [super performKeyEquivalent:event];
}

// ---- NSTextInputClient ---------------------------------------------------------------------
- (void)insertText:(id)string replacementRange:(NSRange)replacementRange
{
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    NSString *text = [string isKindOfClass:[NSAttributedString class]] ? [(NSAttributedString *)string string]
                                                                       : (NSString *)string;
    _textHandled = true;
    TextInputTarget *target = host->textInput;
    if (target && (target->HasMarkedText() || replacementRange.location != NSNotFound))
    {
        target->InsertText(ToUtf16(text), FromNSRange(replacementRange));
        return;
    }
    // 直接输入：和 Windows 一样先 WM_KEYDOWN，再逐字 WM_CHAR。
    if (_currentKeyEvent && !_keyDownSent)
    {
        _keyDownSent = true;
        [self sendKeyDown:_currentKeyEvent];
        if (!LiveWindows().count(host))
            return;
    }
    [self sendCharacters:text event:_currentKeyEvent];
}

- (void)doCommandBySelector:(SEL)selector
{
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    _textHandled = true;
    if (_currentKeyEvent && !_keyDownSent)
    {
        _keyDownSent = true;
        NSEvent *event = _currentKeyEvent;
        [self sendKeyDown:event];
        if (!LiveWindows().count(host))
            return;
        if (const wchar_t control = ControlCharacterForKey(VirtualKeyFromKeyCode(event.keyCode)))
        {
            Send(host, WM_CHAR, static_cast<WPARAM>(control), KeyParam(event, false));
        }
    }
}

- (void)setMarkedText:(id)string selectedRange:(NSRange)selectedRange replacementRange:(NSRange)replacementRange
{
    HostWindowImpl *host = self.host;
    if (!host || !host->textInput)
        return;
    _textHandled = true;
    NSAttributedString *attributed = [string isKindOfClass:[NSAttributedString class]]
                                         ? (NSAttributedString *)string
                                         : [[NSAttributedString alloc] initWithString:(NSString *)string];
    std::vector<msimeui::mac::MarkedSegment> segments;
    std::vector<msimeui::mac::MarkedSegment> *collected = &segments;
    [attributed enumerateAttribute:NSUnderlineStyleAttributeName
                           inRange:NSMakeRange(0, attributed.length)
                           options:0
                        usingBlock:^(id value, NSRange range, BOOL *) {
                          const NSInteger style = [value integerValue];
                          collected->push_back({range.location, range.length, (style & 0xFF) >= NSUnderlineStyleThick});
                        }];
    host->textInput->SetMarkedText(ToUtf16(attributed.string), segments, FromNSRange(selectedRange),
                                   FromNSRange(replacementRange));
}

- (void)unmarkText
{
    HostWindowImpl *host = self.host;
    if (host && host->textInput)
        host->textInput->UnmarkText();
}

- (NSRange)selectedRange
{
    HostWindowImpl *host = self.host;
    return host && host->textInput ? ToNSRange(host->textInput->SelectedRange()) : NSMakeRange(NSNotFound, 0);
}

- (NSRange)markedRange
{
    HostWindowImpl *host = self.host;
    return host && host->textInput ? ToNSRange(host->textInput->MarkedRange()) : NSMakeRange(NSNotFound, 0);
}

- (BOOL)hasMarkedText
{
    HostWindowImpl *host = self.host;
    return host && host->textInput && host->textInput->HasMarkedText();
}

- (NSAttributedString *)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actualRange
{
    HostWindowImpl *host = self.host;
    if (!host || !host->textInput)
        return nil;
    Range16 actual;
    const std::u16string text = host->textInput->Substring(FromNSRange(range), &actual);
    if (actualRange)
        *actualRange = ToNSRange(actual);
    return [[NSAttributedString alloc] initWithString:FromUtf16(text)];
}

- (NSArray<NSAttributedStringKey> *)validAttributesForMarkedText
{
    return @[ NSUnderlineStyleAttributeName, NSMarkedClauseSegmentAttributeName ];
}

- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actualRange
{
    HostWindowImpl *host = self.host;
    RECT client = {};
    Range16 actual;
    if (!host || !host->textInput || !host->textInput->FirstRect(FromNSRange(range), &client, &actual))
    {
        return NSZeroRect;
    }
    if (actualRange)
        *actualRange = ToNSRange(actual);
    const NSRect inView = NSMakeRect(client.left, client.top, std::max<LONG>(client.right - client.left, 1),
                                     std::max<LONG>(client.bottom - client.top, 1));
    const NSRect inWindow = [self convertRect:inView toView:nil];
    return [self.window convertRectToScreen:inWindow];
}

- (NSUInteger)characterIndexForPoint:(NSPoint)point
{
    HostWindowImpl *host = self.host;
    if (!host || !host->textInput)
        return NSNotFound;
    const NSRect inWindow = [self.window convertRectFromScreen:NSMakeRect(point.x, point.y, 0, 0)];
    const NSPoint inView = [self convertPoint:inWindow.origin fromView:nil];
    const size_t index = host->textInput->CharacterIndexForPoint(
        POINT{static_cast<LONG>(std::floor(inView.x)), static_cast<LONG>(std::floor(inView.y))});
    return index == Range16::kNotFound ? NSNotFound : index;
}

// 编辑菜单的动作（有菜单栏的 app 里 Cmd+C 等可能走这里）
- (void)selectAll:(id)sender
{
    [self sendSyntheticCtrl:'A'];
}
- (void)copy:(id)sender
{
    [self sendSyntheticCtrl:'C'];
}
- (void)cut:(id)sender
{
    [self sendSyntheticCtrl:'X'];
}
- (void)paste:(id)sender
{
    [self sendSyntheticCtrl:'V'];
}
- (void)undo:(id)sender
{
    [self sendSyntheticCtrl:'Z'];
}
- (void)sendSyntheticCtrl:(UINT)vk
{
    HostWindowImpl *host = self.host;
    if (!host)
        return;
    g_keyDown[VK_CONTROL] = true;
    Send(host, WM_KEYDOWN, vk, 1);
    g_keyDown[VK_CONTROL] = false;
}
@end

// ---------------------------------------------------------------------------------------------
// 窗口委托：尺寸、位置、焦点、关闭
// ---------------------------------------------------------------------------------------------
@interface MsimeHostDelegate : NSObject <NSWindowDelegate>
@property(nonatomic, assign) HostWindowImpl *host;
@end

@implementation MsimeHostDelegate
- (void)windowDidResize:(NSNotification *)notification
{
    HostWindowImpl *host = self.host;
    if (!host || host->destroyed)
        return;
    const NSSize size = host->view.bounds.size;
    Send(host, WM_SIZE, SIZE_RESTORED,
         MAKELPARAM(static_cast<WORD>(std::lround(size.width)), static_cast<WORD>(std::lround(size.height))));
    [host->window invalidateShadow];
}
- (void)windowDidMove:(NSNotification *)notification
{
    HostWindowImpl *host = self.host;
    if (!host || host->destroyed)
        return;
    POINT origin = {0, 0};
    ClientToScreen(HandleOf(host), &origin);
    Send(host, WM_MOVE, 0, PointParam(origin.x, origin.y));
}
- (void)windowDidBecomeKey:(NSNotification *)notification
{
    HostWindowImpl *host = self.host;
    if (!host || host->destroyed)
        return;
    Send(host, WM_ACTIVATE, WA_ACTIVE, 0);
    if (LiveWindows().count(host))
        Send(host, WM_SETFOCUS, 0, 0);
}
- (void)windowDidResignKey:(NSNotification *)notification
{
    HostWindowImpl *host = self.host;
    if (!host || host->destroyed)
        return;
    Send(host, WM_KILLFOCUS, 0, 0);
    if (LiveWindows().count(host))
        Send(host, WM_ACTIVATE, WA_INACTIVE, 0);
}
- (void)windowDidChangeBackingProperties:(NSNotification *)notification
{
    HostWindowImpl *host = self.host;
    if (!host || host->destroyed)
        return;
    [host->view setNeedsDisplay:YES];
}
- (BOOL)windowShouldClose:(NSWindow *)sender
{
    HostWindowImpl *host = self.host;
    if (host && !host->destroyed)
        Send(host, WM_CLOSE, 0, 0);
    return NO;
}
@end

namespace
{
NSMutableDictionary<NSValue *, MsimeHostDelegate *> *Delegates()
{
    static NSMutableDictionary<NSValue *, MsimeHostDelegate *> *delegates = [NSMutableDictionary dictionary];
    return delegates;
}

void EnsureApplication()
{
    [NSApplication sharedApplication];
}
} // namespace

// ---------------------------------------------------------------------------------------------
// msimeui::mac 接口
// ---------------------------------------------------------------------------------------------
namespace msimeui::mac
{
HWND CreateHostWindow(DWORD exStyle, const wchar_t *title, DWORD style, int x, int y, int width, int height,
                      HWND owner, WNDPROC proc, void *createParam)
{
    EnsureApplication();
    auto *impl = new HostWindowImpl();
    impl->proc = proc;
    impl->style = style;
    impl->exStyle = exStyle;
    impl->canBecomeKey = !(exStyle & WS_EX_NOACTIVATE);
    LiveWindows().insert(impl);

    const bool titled = (style & WS_CAPTION) == WS_CAPTION;
    const bool panel = (exStyle & (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) != 0;
    NSWindowStyleMask mask = titled ? NSWindowStyleMaskTitled : NSWindowStyleMaskBorderless;
    if (titled && (style & WS_SYSMENU))
        mask |= NSWindowStyleMaskClosable;
    if (titled && (style & WS_MINIMIZEBOX))
        mask |= NSWindowStyleMaskMiniaturizable;
    if (style & WS_THICKFRAME)
        mask |= NSWindowStyleMaskResizable;
    if (panel)
        mask |= NSWindowStyleMaskNonactivatingPanel;

    NSScreen *screen = [NSScreen mainScreen];
    const NSRect visible = screen ? screen.visibleFrame : NSMakeRect(0, 0, 1280, 800);
    width = std::max(width, 1);
    height = std::max(height, 1);
    NSRect frame;
    if (x == CW_USEDEFAULT || y == CW_USEDEFAULT)
    {
        frame = NSMakeRect(NSMidX(visible) - width / 2.0, NSMidY(visible) - height / 2.0, width, height);
    }
    else
    {
        frame = ToCocoaFrame(x, y, width, height);
    }
    const NSRect contentRect = titled ? [NSWindow contentRectForFrameRect:frame styleMask:mask] : frame;

    NSWindow *window = nil;
    if (panel)
    {
        MsimeHostPanel *created = [[MsimeHostPanel alloc] initWithContentRect:contentRect
                                                                    styleMask:mask
                                                                      backing:NSBackingStoreBuffered
                                                                        defer:NO];
        created.host = impl;
        created.floatingPanel = (exStyle & WS_EX_TOPMOST) != 0;
        created.becomesKeyOnlyIfNeeded = YES;
        created.hidesOnDeactivate = NO;
        created.worksWhenModal = YES;
        window = created;
        window.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces |
                                    NSWindowCollectionBehaviorFullScreenAuxiliary |
                                    NSWindowCollectionBehaviorIgnoresCycle;
    }
    else
    {
        MsimeHostWindow *created = [[MsimeHostWindow alloc] initWithContentRect:contentRect
                                                                      styleMask:mask
                                                                        backing:NSBackingStoreBuffered
                                                                          defer:NO];
        created.host = impl;
        window = created;
    }
    window.releasedWhenClosed = NO;
    window.title = title ? FromUtf16(msime::text::WideToUtf16(title)) : @"";
    window.acceptsMouseMovedEvents = YES;
    if (!titled)
    {
        window.opaque = NO;
        window.backgroundColor = [NSColor clearColor];
        window.hasShadow = (exStyle & WS_EX_LAYERED) == 0 && !(style & WS_CHILD);
    }
    if (exStyle & WS_EX_TRANSPARENT)
        window.ignoresMouseEvents = YES;
    impl->window = window;
    ApplyLevel(impl);
    if (HostWindowImpl *ownerImpl = Impl(owner))
    {
        (void)ownerImpl; // Win32 的 owner 只影响 Z 序与最小化；这里不建立父子窗口关系
    }

    NSView *container = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, contentRect.size.width, contentRect.size.height)];
    container.wantsLayer = YES;
    container.layer.backgroundColor = CGColorGetConstantColor(kCGColorClear);
    MsimeHostView *view = [[MsimeHostView alloc] initWithFrame:container.bounds];
    view.host = impl;
    view.wantsLayer = YES;
    view.layerContentsRedrawPolicy = NSViewLayerContentsRedrawOnSetNeedsDisplay;
    view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [container addSubview:view];
    window.contentView = container;
    [window makeFirstResponder:view];
    impl->container = container;
    impl->view = view;

    MsimeHostDelegate *delegate = [[MsimeHostDelegate alloc] init];
    delegate.host = impl;
    window.delegate = delegate;
    Delegates()[[NSValue valueWithPointer:impl]] = delegate;

    const RECT windowRect = FromCocoaFrame(window.frame);
    CREATESTRUCTW create = {};
    create.lpCreateParams = createParam;
    create.cx = windowRect.right - windowRect.left;
    create.cy = windowRect.bottom - windowRect.top;
    create.x = windowRect.left;
    create.y = windowRect.top;
    create.style = static_cast<LONG>(style);
    create.lpszName = title;
    create.dwExStyle = exStyle;
    HWND hwnd = HandleOf(impl);
    if (Send(impl, WM_NCCREATE, 0, reinterpret_cast<LPARAM>(&create)) == FALSE && impl->proc)
    {
        // WM_NCCREATE 返回 FALSE：和 Win32 一样创建失败
    }
    if (!Impl(hwnd))
        return nullptr;
    Send(impl, WM_CREATE, 0, reinterpret_cast<LPARAM>(&create));
    if (!Impl(hwnd))
        return nullptr;
    Send(impl, WM_SIZE, SIZE_RESTORED,
         MAKELPARAM(static_cast<WORD>(std::lround(contentRect.size.width)),
                    static_cast<WORD>(std::lround(contentRect.size.height))));
    if (style & WS_VISIBLE)
        ShowWindow(hwnd, SW_SHOW);
    return hwnd;
}

void *GetNSWindow(HWND hwnd)
{
    HostWindowImpl *impl = Impl(hwnd);
    return impl ? (__bridge void *)impl->window : nullptr;
}

void *GetNSView(HWND hwnd)
{
    HostWindowImpl *impl = Impl(hwnd);
    return impl ? (__bridge void *)impl->view : nullptr;
}

HWND HwndFromNSWindow(void *nsWindow)
{
    for (HostWindowImpl *impl : LiveWindows())
    {
        if (!impl->destroyed && (__bridge void *)impl->window == nsWindow)
            return HandleOf(impl);
    }
    return nullptr;
}

void SetHostCanBecomeKey(HWND hwnd, bool canBecomeKey)
{
    if (HostWindowImpl *impl = Impl(hwnd))
        impl->canBecomeKey = canBecomeKey;
}

void EnableManualCaptionDrag(HWND hwnd)
{
    if (HostWindowImpl *impl = Impl(hwnd))
    {
        impl->manualCaptionDrag = true;
        impl->window.movable = NO;
        impl->window.collectionBehavior |= NSWindowCollectionBehaviorFullScreenDisallowsTiling;
    }
}

bool IsCaptionDragging(HWND hwnd)
{
    auto *impl = Impl(hwnd);
    return impl && impl->captionDragging;
}

void SetHostIgnoresMouseEvents(HWND hwnd, bool ignore)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (impl && impl->window.ignoresMouseEvents != ignore)
        impl->window.ignoresMouseEvents = ignore;
}

void SetHostHitRects(HWND hwnd, std::vector<RECT> rects)
{
    if (HostWindowImpl *impl = Impl(hwnd))
        impl->hitRects = std::move(rects);
}

void SetHostShadowWindow(HWND hwnd, HWND shadow, bool visible, float opacity)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return;
    impl->shadow = shadow;
    impl->shadowVisible = visible;
    impl->shadowOpacity = opacity;
    SyncShadowWindow(impl);
}

void SetHostCornerRadius(HWND hwnd, float radius)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return;
    impl->cornerRadius = radius;
    impl->container.layer.cornerRadius = radius;
    impl->container.layer.masksToBounds = radius > 0.0f;
    if (@available(macOS 10.15, *))
    {
        impl->container.layer.cornerCurve = kCACornerCurveContinuous;
    }
    [impl->window invalidateShadow];
}

void SetHostHasShadow(HWND hwnd, bool shadow)
{
    if (HostWindowImpl *impl = Impl(hwnd))
        impl->window.hasShadow = shadow;
}

void SetHostLevel(HWND hwnd, int level)
{
    if (HostWindowImpl *impl = Impl(hwnd))
    {
        impl->window.level = level;
        SyncShadowWindow(impl);
    }
}

void SetHostAlpha(HWND hwnd, float alpha)
{
    if (HostWindowImpl *impl = Impl(hwnd))
    {
        impl->window.alphaValue = std::clamp(alpha, 0.0f, 1.0f);
        SyncShadowWindow(impl);
    }
}

bool LiquidGlassAvailable()
{
#ifdef MSIME_HAS_GLASS_SDK
    if (@available(macOS 26.0, *))
        return true;
#endif
    return false;
}

void SetHostBackdrop(HWND hwnd, float x, float y, float width, float height, float radius, bool dark, float opacity,
                     const HostGlassTint *glassTint)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return;
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    const bool visible = width > 0.0f && height > 0.0f && opacity > 0.0f;
    const bool useGlass = glassTint && LiquidGlassAvailable();
    // 换皮肤会在两种材质之间切换，没用上的那一层藏起来。
    if (!visible || useGlass)
        impl->backdrop.hidden = YES;
    if (!visible || !useGlass)
        impl->glass.hidden = YES;
    if (!visible)
        return;
    const CGFloat containerHeight = impl->container.bounds.size.height;
    const NSRect frame = NSMakeRect(x, containerHeight - y - height, width, height);
    NSAppearance *appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
#ifdef MSIME_HAS_GLASS_SDK
    if (useGlass)
    {
        if (@available(macOS 26.0, *))
        {
            NSGlassEffectView *glass = (NSGlassEffectView *)impl->glass;
            // 切换深浅主题时重建，免得留着旧的明暗。
            if (glass && ![glass.appearance.name isEqualToString:appearance.name])
            {
                [glass removeFromSuperview];
                glass = nil;
            }
            const bool created = !glass;
            if (created)
            {
                glass = [[NSGlassEffectView alloc] initWithFrame:frame];
                glass.style = NSGlassEffectViewStyleRegular;
                glass.appearance = appearance;
                if ([glass respondsToSelector:@selector(set_adaptiveAppearance:)])
                    [glass set_adaptiveAppearance:1];
                impl->glass = glass;
            }
            // 每一帧都会走到这里，值没变就不碰，免得玻璃重新生成。
            NSColor *tint = glassTint->a > 0.0f ? [NSColor colorWithSRGBRed:glassTint->r
                                                                      green:glassTint->g
                                                                       blue:glassTint->b
                                                                      alpha:glassTint->a]
                                                : nil;
            if (tint != glass.tintColor && ![tint isEqual:glass.tintColor])
                glass.tintColor = tint;
            // 圆角交给玻璃自己画：裁图层会切掉边缘的高光。
            if (glass.cornerRadius != radius)
                glass.cornerRadius = radius;
            if (!NSEqualRects(glass.frame, frame))
                glass.frame = frame;
            glass.alphaValue = opacity;
            glass.hidden = NO;
            // 最后才放进窗口：这时会问 _hasActiveAppearance，impl->glass 要已经在了。
            if (created)
                [impl->container addSubview:glass positioned:NSWindowBelow relativeTo:impl->view];
        }
        return;
    }
#endif
    if (!impl->backdrop)
    {
        NSVisualEffectView *backdrop = [[NSVisualEffectView alloc] initWithFrame:NSZeroRect];
        backdrop.blendingMode = NSVisualEffectBlendingModeBehindWindow;
        backdrop.state = NSVisualEffectStateActive;
        backdrop.wantsLayer = YES;
        [impl->container addSubview:backdrop positioned:NSWindowBelow relativeTo:impl->view];
        impl->backdrop = backdrop;
    }
    NSVisualEffectView *backdrop = impl->backdrop;
    backdrop.material = dark ? NSVisualEffectMaterialHUDWindow : NSVisualEffectMaterialPopover;
    backdrop.appearance = appearance;
    backdrop.alphaValue = opacity;
    if (!NSEqualRects(backdrop.frame, frame))
        backdrop.frame = frame;
    backdrop.layer.cornerRadius = radius;
    backdrop.layer.masksToBounds = YES;
    backdrop.hidden = NO;
}

double HostBackingScale(HWND hwnd)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return 1.0;
    return impl->window.backingScaleFactor > 0 ? impl->window.backingScaleFactor : 1.0;
}

bool SnapshotHostWindow(HWND hwnd, const char *pngPath)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl || !pngPath)
        return false;
    MsimeHostView *view = impl->view;
    const NSRect bounds = view.bounds;
    NSBitmapImageRep *rep = [view bitmapImageRepForCachingDisplayInRect:bounds];
    if (!rep)
        return false;
    [view cacheDisplayInRect:bounds toBitmapImageRep:rep];
    // 阴影在伴随窗口里，可能比宿主窗口大：以它的范围为画布，内容叠在上面。
    HostWindowImpl *shadow = Impl(impl->shadow);
    if (shadow && impl->shadowVisible)
    {
        NSView *shadowView = shadow->view;
        NSBitmapImageRep *canvas = [shadowView bitmapImageRepForCachingDisplayInRect:shadowView.bounds];
        [shadowView cacheDisplayInRect:shadowView.bounds toBitmapImageRep:canvas];
        const NSPoint origin = NSMakePoint(NSMinX(impl->window.frame) - NSMinX(shadow->window.frame),
                                           NSMinY(impl->window.frame) - NSMinY(shadow->window.frame));
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:canvas];
        [rep drawInRect:NSMakeRect(origin.x, origin.y, bounds.size.width, bounds.size.height)
                 fromRect:NSZeroRect
                operation:NSCompositingOperationSourceOver
                 fraction:1.0
           respectFlipped:NO
                    hints:nil];
        [NSGraphicsContext restoreGraphicsState];
        rep = canvas;
    }
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    return [png writeToFile:[NSString stringWithUTF8String:pngPath] atomically:YES];
}

int RunMessageLoop()
{
    EnsureApplication();
    if (NSApp.activationPolicy != NSApplicationActivationPolicyRegular)
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp finishLaunching];
    [NSApp activateIgnoringOtherApps:YES];
    [NSApp run];
    return g_quitCode;
}

void SetActiveTextInput(HWND hwnd, TextInputTarget *target)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return;
    if (impl->textInput && impl->textInput != target)
        [impl->view.inputContext discardMarkedText];
    impl->textInput = target;
    [impl->view.inputContext activate];
    [impl->view.inputContext invalidateCharacterCoordinates];
}

void ClearActiveTextInput(HWND hwnd, TextInputTarget *target)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl || impl->textInput != target)
        return;
    [impl->view.inputContext discardMarkedText];
    impl->textInput = nullptr;
}

void InvalidateTextInputCoordinates(HWND hwnd)
{
    if (HostWindowImpl *impl = Impl(hwnd))
        [impl->view.inputContext invalidateCharacterCoordinates];
}

void DiscardMarkedText(HWND hwnd)
{
    if (HostWindowImpl *impl = Impl(hwnd))
        [impl->view.inputContext discardMarkedText];
}

bool CopyTextToPasteboard(const std::wstring &text)
{
    NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
    [pasteboard clearContents];
    return [pasteboard setString:FromUtf16(msime::text::WideToUtf16(text)) forType:NSPasteboardTypeString];
}

std::wstring ReadPasteboardText()
{
    NSString *text = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
    return text ? msime::text::Utf16ToWide(ToUtf16(text)) : std::wstring();
}

HRGN CreateRegionFromRects(std::vector<RECT> rects)
{
    auto *region = new RegionImpl();
    region->rects = std::move(rects);
    LiveRegions().insert(region);
    return reinterpret_cast<HRGN>(region);
}

int MacKeyCodeFromVirtualKey(UINT virtualKey)
{
    return KeyCodeFromVirtualKey(static_cast<int>(virtualKey));
}

std::string ExecutableDirectory()
{
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0)
        return {};
    path.resize(std::strlen(path.c_str()));
    char resolved[PATH_MAX];
    if (realpath(path.c_str(), resolved))
        path = resolved;
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string BundleResourcesDirectory()
{
    NSString *path = [NSBundle mainBundle].resourcePath;
    return path ? std::string(path.UTF8String) : std::string();
}
} // namespace msimeui::mac

// ---------------------------------------------------------------------------------------------
// compat 的宿主表面
// ---------------------------------------------------------------------------------------------
namespace msimeui::apple
{
bool GetHostSurface(HWND hwnd, HostSurface *surface)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl || !surface)
        return false;
    const NSSize size = impl->view.bounds.size;
    surface->width = size.width;
    surface->height = size.height;
    surface->backingScale = impl->window.backingScaleFactor > 0 ? impl->window.backingScaleFactor : 1.0;
    surface->paintContext = impl->painting ? impl->paintContext : nullptr;
    return true;
}
} // namespace msimeui::apple

// ---------------------------------------------------------------------------------------------
// msime_win_ui.h 的函数
// ---------------------------------------------------------------------------------------------
SHORT GetKeyState(int virtualKey)
{
    const NSEventModifierFlags flags = g_hasEventFlags ? g_eventFlags : [NSEvent modifierFlags];
    const NSUInteger buttons = [NSEvent pressedMouseButtons];
    bool down = false;
    bool toggled = false;
    switch (virtualKey)
    {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
        down = flags & NSEventModifierFlagShift;
        break;
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
        // Command 键也算 Ctrl：参考实现的 Ctrl 快捷键在 macOS 上对应 Cmd
        down = (flags & (NSEventModifierFlagControl | NSEventModifierFlagCommand)) || g_keyDown[VK_CONTROL];
        break;
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
        down = flags & NSEventModifierFlagOption;
        break;
    case VK_LWIN:
    case VK_RWIN:
        down = flags & NSEventModifierFlagCommand;
        break;
    case VK_CAPITAL:
        toggled = flags & NSEventModifierFlagCapsLock;
        down = g_keyDown[VK_CAPITAL];
        break;
    case VK_LBUTTON:
        down = buttons & 1;
        break;
    case VK_RBUTTON:
        down = buttons & 2;
        break;
    case VK_MBUTTON:
        down = buttons & 4;
        break;
    default: {
        const auto found = g_keyDown.find(virtualKey);
        down = found != g_keyDown.end() && found->second;
        break;
    }
    }
    SHORT result = down ? static_cast<SHORT>(0xFF80) : 0;
    if (toggled)
        result |= 1;
    return result;
}

SHORT GetAsyncKeyState(int virtualKey)
{
    switch (virtualKey)
    {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_LBUTTON:
    case VK_RBUTTON:
    case VK_MBUTTON:
        return (GetKeyState(virtualKey) & 0x8000) ? static_cast<SHORT>(0x8000) : 0;
    default:
        break;
    }
    const int keyCode = KeyCodeFromVirtualKey(virtualKey);
    if (keyCode < 0)
        return 0;
    return CGEventSourceKeyState(kCGEventSourceStateCombinedSessionState, static_cast<CGKeyCode>(keyCode))
               ? static_cast<SHORT>(0x8000)
               : 0;
}

HCURSOR LoadCursorW(HINSTANCE, LPCWSTR cursorName)
{
    return reinterpret_cast<HCURSOR>(const_cast<LPWSTR>(cursorName));
}

HCURSOR SetCursor(HCURSOR cursor)
{
    HCURSOR previous = g_cursor;
    g_cursor = cursor;
    if (cursor)
        [CursorFor(cursor) set];
    return previous;
}

UINT GetDoubleClickTime()
{
    return static_cast<UINT>(std::lround([NSEvent doubleClickInterval] * 1000.0));
}

UINT GetCaretBlinkTime()
{
    return 530;
}

int SystemParametersInfoW(UINT action, UINT, PVOID value, UINT)
{
    switch (action)
    {
    case SPI_GETWHEELSCROLLLINES:
    case SPI_GETWHEELSCROLLCHARS:
        if (!value)
            return FALSE;
        *static_cast<UINT *>(value) = 3;
        return TRUE;
    case SPI_GETCLIENTAREAANIMATION:
        if (!value)
            return FALSE;
        *static_cast<int *>(value) = [NSWorkspace sharedWorkspace].accessibilityDisplayShouldReduceMotion ? FALSE : TRUE;
        return TRUE;
    case SPI_GETWORKAREA: {
        if (!value)
            return FALSE;
        NSScreen *screen = [NSScreen mainScreen];
        *static_cast<RECT *>(value) = screen ? FromCocoaFrame(screen.visibleFrame) : RECT{0, 0, 1280, 800};
        return TRUE;
    }
    default:
        return FALSE;
    }
}

static std::map<UINT_PTR, NSTimer *> &ThreadTimers()
{
    static auto *const timers = new std::map<UINT_PTR, NSTimer *>;
    return *timers;
}

UINT_PTR SetTimer(HWND hwnd, UINT_PTR id, UINT elapseMs, TIMERPROC proc)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (hwnd && !impl)
        return 0;
    if (!hwnd)
    {
        id = ++g_nextThreadTimerId;
    }
    auto &timers = impl ? impl->timers : ThreadTimers();
    const auto existing = timers.find(id);
    if (existing != timers.end())
    {
        [existing->second invalidate];
        timers.erase(existing);
    }
    const NSTimeInterval interval = std::max<UINT>(elapseMs, 10) / 1000.0;
    NSTimer *timer = [NSTimer timerWithTimeInterval:interval
                                            repeats:YES
                                              block:^(NSTimer *) {
                                                if (hwnd && !Impl(hwnd))
                                                    return;
                                                if (proc)
                                                {
                                                    proc(hwnd, WM_TIMER, id,
                                                         static_cast<DWORD>(CACurrentMediaTime() * 1000.0));
                                                }
                                                else if (HostWindowImpl *target = Impl(hwnd))
                                                {
                                                    Send(target, WM_TIMER, id, 0);
                                                }
                                              }];
    [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
    timers[id] = timer;
    return id;
}

int KillTimer(HWND hwnd, UINT_PTR id)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (hwnd && !impl)
        return FALSE;
    auto &timers = impl ? impl->timers : ThreadTimers();
    const auto found = timers.find(id);
    if (found == timers.end())
        return FALSE;
    [found->second invalidate];
    timers.erase(found);
    return TRUE;
}

int InvalidateRect(HWND hwnd, const RECT *rect, int)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return FALSE;
    const NSRect dirty = rect ? NSMakeRect(rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top)
                              : NSZeroRect;
    if (impl->painting)
    {
        // 绘制中的失效会被这一帧吞掉：留到下一轮（下一个显示刷新）
        dispatch_async(dispatch_get_main_queue(), ^{
          if (HostWindowImpl *later = Impl(hwnd))
          {
              if (rect)
                  [later->view setNeedsDisplayInRect:dirty];
              else
                  [later->view setNeedsDisplay:YES];
          }
        });
        return TRUE;
    }
    if (rect)
        [impl->view setNeedsDisplayInRect:dirty];
    else
        [impl->view setNeedsDisplay:YES];
    return TRUE;
}

int UpdateWindow(HWND hwnd)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return FALSE;
    [impl->view displayIfNeeded];
    return TRUE;
}

int GetClientRect(HWND hwnd, LPRECT rect)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl || !rect)
        return FALSE;
    const NSSize size = impl->view.bounds.size;
    *rect = {0, 0, static_cast<LONG>(std::lround(size.width)), static_cast<LONG>(std::lround(size.height))};
    return TRUE;
}

int GetWindowRect(HWND hwnd, LPRECT rect)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl || !rect)
        return FALSE;
    *rect = FromCocoaFrame(impl->window.frame);
    return TRUE;
}

int ScreenToClient(HWND hwnd, LPPOINT point)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl || !point)
        return FALSE;
    const NSRect inWindow =
        [impl->window convertRectFromScreen:NSMakeRect(point->x, PrimaryHeight() - point->y, 0, 0)];
    const NSPoint inView = [impl->view convertPoint:inWindow.origin fromView:nil];
    point->x = static_cast<LONG>(std::lround(inView.x));
    point->y = static_cast<LONG>(std::lround(inView.y));
    return TRUE;
}

int ClientToScreen(HWND hwnd, LPPOINT point)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl || !point)
        return FALSE;
    const NSPoint inWindow = [impl->view convertPoint:NSMakePoint(point->x, point->y) toView:nil];
    const NSRect screen = [impl->window convertRectToScreen:NSMakeRect(inWindow.x, inWindow.y, 0, 0)];
    point->x = static_cast<LONG>(std::lround(screen.origin.x));
    point->y = static_cast<LONG>(std::lround(PrimaryHeight() - screen.origin.y));
    return TRUE;
}

int GetCursorPos(LPPOINT point)
{
    if (!point)
        return FALSE;
    const NSPoint location = [NSEvent mouseLocation];
    point->x = static_cast<LONG>(std::floor(location.x));
    point->y = static_cast<LONG>(std::floor(PrimaryHeight() - location.y));
    return TRUE;
}

int ShowWindow(HWND hwnd, int command)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return FALSE;
    NSWindow *window = impl->window;
    const bool wasVisible = window.isVisible;
    const bool noActivate = (impl->exStyle & (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) != 0 || !impl->canBecomeKey;
    switch (command)
    {
    case SW_HIDE:
        if (wasVisible)
        {
            [window orderOut:nil];
            SyncShadowWindow(impl);
            Send(impl, WM_SHOWWINDOW, FALSE, 0);
        }
        break;
    case SW_SHOWNOACTIVATE:
    case SW_SHOWNA:
    case SW_SHOWMINNOACTIVE:
        [window orderFrontRegardless];
        SyncShadowWindow(impl);
        if (!wasVisible)
            Send(impl, WM_SHOWWINDOW, TRUE, 0);
        break;
    case SW_MINIMIZE:
    case SW_SHOWMINIMIZED:
        [window miniaturize:nil];
        break;
    case SW_MAXIMIZE:
        if (!window.isZoomed)
            [window zoom:nil];
        [window makeKeyAndOrderFront:nil];
        break;
    default:
        if (window.isMiniaturized)
            [window deminiaturize:nil];
        if (noActivate)
        {
            [window orderFrontRegardless];
        }
        else
        {
            [window makeKeyAndOrderFront:nil];
            [NSApp activateIgnoringOtherApps:YES];
        }
        SyncShadowWindow(impl);
        if (!wasVisible)
            Send(impl, WM_SHOWWINDOW, TRUE, 0);
        break;
    }
    return wasVisible ? TRUE : FALSE;
}

int SetWindowPos(HWND hwnd, HWND insertAfter, int x, int y, int cx, int cy, UINT flags)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return FALSE;
    NSWindow *window = impl->window;
    if (!(flags & SWP_NOMOVE) || !(flags & SWP_NOSIZE))
    {
        const RECT current = FromCocoaFrame(window.frame);
        const int left = (flags & SWP_NOMOVE) ? current.left : x;
        const int top = (flags & SWP_NOMOVE) ? current.top : y;
        const int width = (flags & SWP_NOSIZE) ? current.right - current.left : std::max(cx, 1);
        const int height = (flags & SWP_NOSIZE) ? current.bottom - current.top : std::max(cy, 1);
        const NSRect frame = ToCocoaFrame(left, top, width, height);
        if (!NSEqualRects(frame, window.frame))
            [window setFrame:frame display:!(flags & SWP_NOREDRAW) && window.isVisible];
    }
    if (!(flags & SWP_NOZORDER))
    {
        if (insertAfter == HWND_TOPMOST)
        {
            impl->exStyle |= WS_EX_TOPMOST;
            ApplyLevel(impl);
        }
        else if (insertAfter == HWND_NOTOPMOST)
        {
            impl->exStyle &= ~static_cast<DWORD>(WS_EX_TOPMOST);
            ApplyLevel(impl);
        }
        SyncShadowWindow(impl);
        if (window.isVisible && insertAfter != HWND_BOTTOM)
            [window orderFrontRegardless];
        else if (window.isVisible && insertAfter == HWND_BOTTOM)
            [window orderBack:nil];
    }
    if (flags & SWP_SHOWWINDOW)
        ShowWindow(hwnd, (flags & SWP_NOACTIVATE) ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (flags & SWP_HIDEWINDOW)
        ShowWindow(hwnd, SW_HIDE);
    return TRUE;
}

int MoveWindow(HWND hwnd, int x, int y, int width, int height, int repaint)
{
    return SetWindowPos(hwnd, nullptr, x, y, width, height,
                        SWP_NOZORDER | SWP_NOACTIVATE | (repaint ? 0 : SWP_NOREDRAW));
}

int IsWindow(HWND hwnd)
{
    return Impl(hwnd) ? TRUE : FALSE;
}

int IsWindowVisible(HWND hwnd)
{
    HostWindowImpl *impl = Impl(hwnd);
    return impl && impl->window.isVisible ? TRUE : FALSE;
}

int DestroyWindow(HWND hwnd)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return FALSE;
    Send(impl, WM_DESTROY, 0, 0);
    Send(impl, WM_NCDESTROY, 0, 0);
    impl->destroyed = true;
    for (auto &timer : impl->timers)
        [timer.second invalidate];
    impl->timers.clear();
    if (g_capture == hwnd)
        g_capture = nullptr;
    impl->view.host = nullptr;
    if ([impl->window isKindOfClass:[MsimeHostWindow class]])
        ((MsimeHostWindow *)impl->window).host = nullptr;
    else if ([impl->window isKindOfClass:[MsimeHostPanel class]])
        ((MsimeHostPanel *)impl->window).host = nullptr;
    impl->window.delegate = nil;
    DestroyWindow(impl->shadow);
    if (impl->window.parentWindow)
        [impl->window.parentWindow removeChildWindow:impl->window];
    [impl->window orderOut:nil];
    [impl->window close];
    LiveWindows().erase(impl);
    [Delegates() removeObjectForKey:[NSValue valueWithPointer:impl]];
    // 调用栈上可能还有这个窗口的事件处理：内存留到下一轮再释放
    dispatch_async(dispatch_get_main_queue(), ^{
      delete impl;
    });
    return TRUE;
}

HWND WindowFromPoint(POINT point)
{
    const NSPoint cocoa = NSMakePoint(point.x, PrimaryHeight() - point.y);
    const NSInteger number = [NSWindow windowNumberAtPoint:cocoa belowWindowWithWindowNumber:0];
    NSWindow *window = [NSApp windowWithWindowNumber:number];
    return window ? msimeui::mac::HwndFromNSWindow((__bridge void *)window) : nullptr;
}

LRESULT DefWindowProcW(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    HostWindowImpl *impl = Impl(hwnd);
    switch (message)
    {
    case WM_NCCREATE:
        return TRUE;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_NCHITTEST: {
        if (!impl)
            return HTNOWHERE;
        POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &point);
        RECT client = {};
        GetClientRect(hwnd, &client);
        return PtInRect(&client, point) ? HTCLIENT : HTNOWHERE;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT)
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return FALSE;
    case WM_MOUSEACTIVATE:
        return impl && (impl->exStyle & WS_EX_NOACTIVATE) ? MA_NOACTIVATE : MA_ACTIVATE;
    case WM_NCLBUTTONUP:
        if (!impl)
            return 0;
        if (wParam == HTCLOSE)
            SendMessageW(hwnd, WM_CLOSE, 0, 0);
        else if (wParam == HTMINBUTTON)
            [impl->window miniaturize:nil];
        else if (wParam == HTMAXBUTTON)
            [impl->window zoom:nil];
        return 0;
    case WM_NCLBUTTONDOWN:
        return 0;
    default:
        return 0;
    }
}

LRESULT SendMessageW(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    HostWindowImpl *impl = Impl(hwnd);
    return impl ? Send(impl, message, wParam, lParam) : 0;
}

int PostMessageW(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (hwnd && !Impl(hwnd))
        return FALSE;
    dispatch_async(dispatch_get_main_queue(), ^{
      if (HostWindowImpl *impl = Impl(hwnd))
          Send(impl, message, wParam, lParam);
    });
    return TRUE;
}

LONG_PTR GetWindowLongPtrW(HWND hwnd, int index)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return 0;
    switch (index)
    {
    case GWLP_USERDATA:
        return impl->userData;
    case GWL_STYLE:
        return static_cast<LONG_PTR>(impl->style | (impl->window.isVisible ? WS_VISIBLE : 0));
    case GWL_EXSTYLE:
        return static_cast<LONG_PTR>(impl->exStyle);
    case GWLP_WNDPROC:
        return reinterpret_cast<LONG_PTR>(impl->proc);
    default:
        return 0;
    }
}

LONG_PTR SetWindowLongPtrW(HWND hwnd, int index, LONG_PTR value)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return 0;
    LONG_PTR previous = GetWindowLongPtrW(hwnd, index);
    switch (index)
    {
    case GWLP_USERDATA:
        impl->userData = value;
        break;
    case GWL_STYLE:
        impl->style = static_cast<DWORD>(value) & ~static_cast<DWORD>(WS_VISIBLE);
        break;
    case GWL_EXSTYLE:
        impl->exStyle = static_cast<DWORD>(value);
        msimeui::mac::SetHostIgnoresMouseEvents(hwnd, (impl->exStyle & WS_EX_TRANSPARENT) != 0);
        ApplyLevel(impl);
        break;
    case GWLP_WNDPROC:
        impl->proc = reinterpret_cast<WNDPROC>(value);
        break;
    default:
        break;
    }
    return previous;
}

HWND SetCapture(HWND hwnd)
{
    HWND previous = g_capture;
    g_capture = Impl(hwnd) ? hwnd : nullptr;
    if (previous && previous != g_capture)
    {
        if (HostWindowImpl *impl = Impl(previous))
            Send(impl, WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(g_capture));
    }
    return previous;
}

int ReleaseCapture()
{
    HWND previous = g_capture;
    g_capture = nullptr;
    if (HostWindowImpl *impl = Impl(previous))
        Send(impl, WM_CAPTURECHANGED, 0, 0);
    return TRUE;
}

HWND GetCapture()
{
    return Impl(g_capture) ? g_capture : nullptr;
}

HWND SetFocus(HWND hwnd)
{
    HWND previous = GetFocus();
    HostWindowImpl *impl = Impl(hwnd);
    if (impl && impl->canBecomeKey)
    {
        if (!impl->window.isKeyWindow && impl->window.isVisible)
            [impl->window makeKeyWindow];
        [impl->window makeFirstResponder:impl->view];
    }
    return previous;
}

HWND GetFocus()
{
    NSWindow *key = [NSApp keyWindow];
    return key ? msimeui::mac::HwndFromNSWindow((__bridge void *)key) : nullptr;
}

int TrackMouseEvent(LPTRACKMOUSEEVENT track)
{
    if (!track)
        return FALSE;
    HostWindowImpl *impl = Impl(track->hwndTrack);
    if (!impl)
        return FALSE;
    if (track->dwFlags & TME_CANCEL)
    {
        if (track->dwFlags & TME_LEAVE)
            impl->trackLeave = false;
        return TRUE;
    }
    if (track->dwFlags & TME_LEAVE)
    {
        impl->trackLeave = true;
        POINT cursor = {};
        GetCursorPos(&cursor);
        ScreenToClient(track->hwndTrack, &cursor);
        RECT client = {};
        GetClientRect(track->hwndTrack, &client);
        if (!PtInRect(&client, cursor))
        {
            // 鼠标已经不在窗口里：和 Win32 一样马上排一个 WM_MOUSELEAVE
            HWND hwnd = track->hwndTrack;
            impl->trackLeave = false;
            PostMessageW(hwnd, WM_MOUSELEAVE, 0, 0);
        }
    }
    return TRUE;
}

void PostQuitMessage(int exitCode)
{
    g_quitCode = exitCode;
    dispatch_async(dispatch_get_main_queue(), ^{
      [NSApp stop:nil];
      NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                         location:NSZeroPoint
                                    modifierFlags:0
                                        timestamp:0
                                     windowNumber:0
                                          context:nil
                                          subtype:0
                                            data1:0
                                            data2:0];
      [NSApp postEvent:wake atStart:YES];
    });
}

HRGN CreateRectRgn(int left, int top, int right, int bottom)
{
    return msimeui::mac::CreateRegionFromRects({RECT{left, top, right, bottom}});
}

int SetWindowRgn(HWND hwnd, HRGN region, int redraw)
{
    HostWindowImpl *impl = Impl(hwnd);
    if (!impl)
        return 0;
    auto *rgn = reinterpret_cast<RegionImpl *>(region);
    if (rgn && LiveRegions().count(rgn))
    {
        impl->region = rgn->rects;
        impl->hasRegion = true;
        LiveRegions().erase(rgn);
        delete rgn;
    }
    else
    {
        impl->region.clear();
        impl->hasRegion = false;
    }
    if (redraw)
        [impl->view setNeedsDisplay:YES];
    [impl->window invalidateShadow];
    return 1;
}

int DeleteObject(HGDIOBJ object)
{
    auto *rgn = static_cast<RegionImpl *>(object);
    if (rgn && LiveRegions().count(rgn))
    {
        LiveRegions().erase(rgn);
        delete rgn;
        return TRUE;
    }
    return FALSE;
}
