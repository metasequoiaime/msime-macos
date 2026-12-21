// 面板的进程内宿主（见 panel_host_mac.h）。
//
// winshim 的 BOOL 是 int，objc 的 BOOL 是 bool：先按 ui/src/mac/WinPrelude.h 的顺序包含 windows.h，
// 之后的 C++ 头都包在 #define BOOL MSIME_WIN_BOOL … #undef BOOL 里。
#define BOOL MSIME_WIN_BOOL
#include <windows.h>
#undef BOOL

#import <AppKit/AppKit.h>
#include <ApplicationServices/ApplicationServices.h>

#define BOOL MSIME_WIN_BOOL
#include "panels/panel_host_mac.h"

#include "ipc/ipc.h"
#include "msimeui/mac/HostWindow.h"
#include "settings/settings_launcher.h"
#undef BOOL

#include <algorithm>
#include <array>
#include <iterator>
#include <unordered_map>

namespace msime::panels
{
namespace
{
struct PanelSlot
{
    std::unique_ptr<msimeui::Window> window;
    id closeObserver = nil;
    std::uint64_t generation = 0;
};

std::array<PanelSlot, 3> &Slots()
{
    static std::array<PanelSlot, 3> slots;
    return slots;
}

PanelSlot &SlotFor(PanelKind kind)
{
    return Slots()[static_cast<size_t>(kind)];
}

struct ThemedProc
{
    WNDPROC original = nullptr;
    msimeui::Theme theme;
};

std::unordered_map<HWND, ThemedProc> &ThemedProcs()
{
    static std::unordered_map<HWND, ThemedProc> procs;
    return procs;
}

LRESULT CALLBACK ThemedWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto it = ThemedProcs().find(hwnd);
    if (it == ThemedProcs().end())
        return DefWindowProcW(hwnd, message, wParam, lParam);
    const WNDPROC original = it->second.original;
    LRESULT result = 0;
    {
        ScopedPanelTheme scope(it->second.theme);
        result = original ? original(hwnd, message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
    }
    if (message == WM_NCDESTROY)
        ThemedProcs().erase(hwnd);
    return result;
}

void ForgetSlotWindow(PanelKind kind, msimeui::Window *expected)
{
    PanelSlot &slot = SlotFor(kind);
    if (slot.window.get() != expected)
        return;
    ++slot.generation;
    if (slot.closeObserver)
    {
        [[NSNotificationCenter defaultCenter] removeObserver:slot.closeObserver];
        slot.closeObserver = nil;
    }
    // 窗口已经销毁（DestroyWindow 关掉了 NSWindow），这里释放 msimeui::Window 与 scene：面板的析构
    // 停掉它自己的计时器 / 剪贴板监视，相当于参考实现里面板进程退出。
    slot.window.reset();
}

void BringToFront(HWND hwnd)
{
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    if (NSWindow *window = (__bridge NSWindow *)msimeui::mac::GetNSWindow(hwnd))
        [window orderFrontRegardless];
}
} // namespace

ScopedPanelTheme::ScopedPanelTheme(const msimeui::Theme &theme) : saved_(msimeui::ThemeManager::GetCurrent())
{
    msimeui::ThemeManager::SetCurrent(theme);
}

ScopedPanelTheme::~ScopedPanelTheme()
{
    msimeui::ThemeManager::SetCurrent(std::move(saved_));
}

void InstallPanelTheme(HWND hwnd, const msimeui::Theme &theme)
{
    if (!hwnd)
        return;
    auto &procs = ThemedProcs();
    auto it = procs.find(hwnd);
    if (it != procs.end())
    {
        it->second.theme = theme;
        return;
    }
    ThemedProc entry;
    entry.original = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
    entry.theme = theme;
    procs.emplace(hwnd, std::move(entry));
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ThemedWindowProc));
}

bool IsPanelOpen(PanelKind kind)
{
    PanelSlot &slot = SlotFor(kind);
    return slot.window && IsWindow(slot.window->GetHandle());
}

msimeui::Window *PanelWindow(PanelKind kind)
{
    return IsPanelOpen(kind) ? SlotFor(kind).window.get() : nullptr;
}

bool OpenPanel(PanelKind kind, const PanelFactory &factory)
{
    PanelSlot &slot = SlotFor(kind);
    if (IsPanelOpen(kind))
    {
        BringToFront(slot.window->GetHandle());
        return true;
    }
    ForgetSlotWindow(kind, slot.window.get());

    std::unique_ptr<msimeui::Window> window = factory ? factory() : nullptr;
    if (!window || !IsWindow(window->GetHandle()))
        return false;
    // 输入法进程不能因为面板关闭而退出消息循环（参考实现里面板是独立进程，关窗即退出）。
    window->SetQuitOnDestroy(false);
    // 点击面板不抢键盘焦点：文本框仍是输入法的活动客户端，面板上屏的文字才有去处。
    window->SetStealFocusOnClick(false);
    const HWND hwnd = window->GetHandle();
    msimeui::Window *raw = window.get();
    const std::uint64_t generation = ++slot.generation;
    slot.window = std::move(window);
    if (NSWindow *nsWindow = (__bridge NSWindow *)msimeui::mac::GetNSWindow(hwnd))
    {
        slot.closeObserver = [[NSNotificationCenter defaultCenter]
            addObserverForName:NSWindowWillCloseNotification
                        object:nsWindow
                         queue:nil
                    usingBlock:^(NSNotification *) {
                      // 可能还在这个窗口的消息处理栈上：下一轮再释放。捕获打开代次，
                      // 防止旧窗口的析构通知误伤已经复用同一地址的新面板。
                      dispatch_async(dispatch_get_main_queue(), ^{
                        PanelSlot &current = SlotFor(kind);
                        if (current.generation != generation)
                            return;
                        ForgetSlotWindow(kind, raw);
                      });
                    }];
    }
    BringToFront(hwnd);
    UpdateWindow(hwnd);
    return true;
}

bool ClosePanel(PanelKind kind)
{
    PanelSlot &slot = SlotFor(kind);
    if (!IsPanelOpen(kind))
    {
        ForgetSlotWindow(kind, slot.window.get());
        return true;
    }
    // 参考实现 CloseApplication 是 PostMessage(WM_CLOSE)；面板的 WM_CLOSE 走 DefWindowProc → DestroyWindow。
    PostMessageW(slot.window->GetHandle(), WM_CLOSE, 0, 0);
    return true;
}

void SetPanelKeyboardFocus(HWND hwnd, bool focused)
{
    NSWindow *window = hwnd ? (__bridge NSWindow *)msimeui::mac::GetNSWindow(hwnd) : nil;
    if (!window)
        return;
    if (focused)
    {
        if ((NSEvent.pressedMouseButtons & 1) == 0)
            return;
        msimeui::mac::SetHostCanBecomeKey(hwnd, true);
        [window makeKeyWindow];
        return;
    }
    msimeui::mac::SetHostCanBecomeKey(hwnd, false);
    if (window.isKeyWindow)
        [window resignKeyWindow];
}

bool HasActiveClient()
{
    return GetActivePipeClient().client_id != 0;
}

bool CommitTextToActiveClient(const std::wstring &text)
{
    if (text.empty())
        return false;
    const PipeClientActivation active = GetActivePipeClient();
    if (active.client_id == 0)
        return false;
    // 线格式容量按 UTF-16 码元计（FanyImeWireChar 是 char16_t），wchar_t 是码点：每段最多一半容量的
    // 码点，保证一段编码成 UTF-16 后放得下；不在代理对中间切开（wstring 里本来就没有代理对）。
    constexpr size_t kCapacity = sizeof(((FanyImeNamedpipeDataToTsfWorkerThread *)nullptr)->data) /
                                 sizeof(((FanyImeNamedpipeDataToTsfWorkerThread *)nullptr)->data[0]);
    constexpr size_t kMaxCodePointsPerPacket = (kCapacity - 1) / 2;
    size_t offset = 0;
    while (offset < text.size())
    {
        const size_t length = (std::min)(kMaxCodePointsPerPacket, text.size() - offset);
        if (!SendToTsfWorkerThreadClientViaNamedpipe(active.client_id, active.epoch, FanyImeWorkerReplyType::InsertText,
                                                     text.substr(offset, length)))
            return offset > 0;
        offset += length;
    }
    return true;
}

bool CanPostKeyEvents(bool prompt)
{
    if (CGPreflightPostEventAccess())
        return true;
    if (prompt)
    {
        static bool requested = false;
        if (!requested)
        {
            requested = true;
            CGRequestPostEventAccess();
        }
    }
    return false;
}

namespace
{
ImeKeyInjector &KeyInjector()
{
    static ImeKeyInjector injector;
    return injector;
}
} // namespace

void SetImeKeyInjector(ImeKeyInjector injector)
{
    KeyInjector() = std::move(injector);
}

void ClearImeKeyInjector()
{
    KeyInjector() = nullptr;
}

bool HasImeKeyInjector()
{
    return static_cast<bool>(KeyInjector());
}

bool PostKeyStroke(unsigned virtualKey, const KeyStrokeModifiers &modifiers, wchar_t character,
                   wchar_t characterIgnoringModifiers)
{
    if (const ImeKeyInjector &injector = KeyInjector(); injector)
    {
        ImeKeyStroke stroke;
        stroke.virtualKey = virtualKey;
        stroke.character = character;
        stroke.characterIgnoringModifiers = characterIgnoringModifiers;
        stroke.shift = modifiers.shift;
        stroke.command = modifiers.command;
        stroke.option = modifiers.option;
        stroke.control = modifiers.control;
        if (injector(stroke))
            return true;
    }
    if (!CanPostKeyEvents(false))
        return false;
    const int keyCode = msimeui::mac::MacKeyCodeFromVirtualKey(virtualKey);
    if (keyCode < 0)
        return false;
    // 修饰键：kVK_Shift 0x38、kVK_Command 0x37、kVK_Option 0x3A、kVK_Control 0x3B。
    struct Modifier
    {
        bool active;
        CGKeyCode code;
        CGEventFlags flag;
    };
    const Modifier order[] = {
        {modifiers.command, 0x37, kCGEventFlagMaskCommand},
        {modifiers.option, 0x3A, kCGEventFlagMaskAlternate},
        {modifiers.control, 0x3B, kCGEventFlagMaskControl},
        {modifiers.shift, 0x38, kCGEventFlagMaskShift},
    };
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    CGEventFlags flags = 0;
    const auto post = [&](CGKeyCode code, bool down) {
        if (CGEventRef event = CGEventCreateKeyboardEvent(source, code, down))
        {
            CGEventSetFlags(event, flags);
            CGEventPost(kCGHIDEventTap, event);
            CFRelease(event);
        }
    };
    for (const Modifier &modifier : order)
    {
        if (!modifier.active)
            continue;
        flags |= modifier.flag;
        post(modifier.code, true);
    }
    post(static_cast<CGKeyCode>(keyCode), true);
    post(static_cast<CGKeyCode>(keyCode), false);
    for (auto it = std::rbegin(order); it != std::rend(order); ++it)
    {
        if (!it->active)
            continue;
        flags &= ~it->flag;
        post(it->code, false);
    }
    if (source)
        CFRelease(source);
    return true;
}

bool ForegroundIsAnotherApplication()
{
    NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
    return front && front.processIdentifier != [NSProcessInfo processInfo].processIdentifier;
}

void RegisterInProcessPanels()
{
    SetInProcessPanelHandlers(InProcessPanel::Emoji, &OpenEmojiPanelInProcess, &CloseEmojiPanelInProcess);
    SetInProcessPanelHandlers(InProcessPanel::Keyboard, &OpenKeyboardPanelInProcess, &CloseKeyboardPanelInProcess);
    SetInProcessPanelHandlers(InProcessPanel::Handwriting, &OpenHandwritingPanelInProcess,
                              &CloseHandwritingPanelInProcess);
}
} // namespace msime::panels

// 自动注册：输入法 app 以 -ObjC 链接，静态库里定义了 ObjC 类的目标文件一定会被链接进来，+load 在
// 进程载入时执行。此时 C++ 静态对象可能还没构造好，所以投递到主队列（NSApp 跑起来之后）再注册。
@interface MsimeInProcessPanelsRegistrar : NSObject
@end

@implementation MsimeInProcessPanelsRegistrar
+ (void)load
{
    dispatch_async(dispatch_get_main_queue(), ^{
      msime::panels::RegisterInProcessPanels();
    });
}
@end
