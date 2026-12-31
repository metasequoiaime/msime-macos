#pragma once

// msimeui 在 macOS 上的宿主窗口（HWND）。HWND 是一个不透明句柄，背后是 NSWindow / NSPanel 加一个自绘的
// layer-backed NSView；视图把 AppKit 事件翻译成 Win32 消息（WM_MOUSEMOVE、WM_LBUTTONDOWN、WM_KEYDOWN、
// WM_CHAR、WM_PAINT、WM_TIMER……，wParam / lParam 的含义与 Win32 相同，坐标单位是 point）交给窗口过程。
// 这样参考实现里“自己建 HWND、在窗口过程里把消息转给 msimeui::Window::DispatchImportedMessage”的
// 宿主代码（候选窗、悬浮工具栏等）可以按原样写；msimeui::Window::Create 也是用它建窗口的。
//
// 所有函数都只能在主线程调用。
#include <windows.h>

#include <string>
#include <vector>

namespace msimeui::mac
{
// 对应 CreateWindowExW：x/y/width/height 是窗口外框，左上原点的全局屏幕坐标（point），
// CW_USEDEFAULT 时居中于主屏。创建过程中依次向 proc 发送 WM_NCCREATE（lParam 为 CREATESTRUCTW*，
// lpCreateParams = createParam）、WM_CREATE。窗口初始隐藏（除非 style 含 WS_VISIBLE）。
//
// 样式映射：
//   WS_CAPTION / WS_OVERLAPPEDWINDOW    带标题栏的普通 NSWindow（WS_THICKFRAME 可缩放，WS_MINIMIZEBOX 可最小化）
//   WS_POPUP                             无边框窗口（WS_THICKFRAME 时可缩放）
//   WS_EX_NOACTIVATE / WS_EX_TOOLWINDOW  NSPanel + NSWindowStyleMaskNonactivatingPanel：点击不激活应用、
//                                        不抢键盘焦点（默认不能成为 key window，见 SetHostCanBecomeKey），
//                                        hidesOnDeactivate = NO，出现在所有桌面空间与全屏应用之上
//   WS_EX_TOPMOST                        浮动层级（和 WS_EX_NOACTIVATE 一起时用弹出菜单层级，IME 候选窗用）
//   WS_EX_TRANSPARENT                    ignoresMouseEvents = YES
//   WS_EX_LAYERED / WS_POPUP             窗口背景透明，内容的 alpha 生效；全透明（alpha 为 0）的像素点击穿透到
//                                        下面的窗口，见 SetHostHitRects
HWND CreateHostWindow(DWORD exStyle, const wchar_t *title, DWORD style, int x, int y, int width, int height,
                      HWND owner, WNDPROC proc, void *createParam);

// 底层对象（NSWindow * / NSView *，以 void * 返回，ObjC++ 里 (__bridge NSWindow *) 转换）。
void *GetNSWindow(HWND hwnd);
void *GetNSView(HWND hwnd);
// 反查：NSWindow * → HWND（不是 msimeui 的窗口时返回 nullptr）。
HWND HwndFromNSWindow(void *nsWindow);

// 非激活面板默认不能成为 key window（候选窗绝不能抢焦点）。需要键盘输入的面板（表情面板的搜索框）打开它；
// 面板成为 key window 时也不会激活应用。
void SetHostCanBecomeKey(HWND hwnd, bool canBecomeKey);
// 浮动面板按抓取点手动移动，绕过系统窗口平铺手势。
void EnableManualCaptionDrag(HWND hwnd);
bool IsCaptionDragging(HWND hwnd);
// 整窗鼠标穿透（对应 WS_EX_TRANSPARENT 的动态切换）。只在真的要切换时用：设过一次之后，系统不再让这个窗口的
// 透明像素穿透（NSWindow.ignoresMouseEvents 的规则，改回 false 也恢复不了）。想暂时藏起窗口用 SetHostAlpha(0)。
void SetHostIgnoresMouseEvents(HWND hwnd, bool ignore);
// 无边框窗口里即使画成全透明也要接收鼠标的矩形（客户区 point），比如没有底色的按钮。每次重绘都在内容下面
// 垫一层肉眼看不见的底色（alpha 1/255），系统就把这些像素当成窗口的一部分。下一次重绘生效。
void SetHostHitRects(HWND hwnd, std::vector<RECT> rects);
// 阴影的伴随窗口（ShadowWindow 用）：作为子窗口紧贴在 hwnd 下面，随它移动、显示、隐藏和销毁，透明度是 hwnd 的
// 乘以 opacity。visible 为 false 时藏起来。
void SetHostShadowWindow(HWND hwnd, HWND shadow, bool visible, float opacity);
// 窗口圆角（point）；0 取消。无边框窗口用它代替 DWMWCP_ROUND。
void SetHostCornerRadius(HWND hwnd, float radius);
// 系统阴影。
void SetHostHasShadow(HWND hwnd, bool shadow);
// 窗口层级（NSWindowLevel 的数值，比如 NSPopUpMenuWindowLevel = 101）。
void SetHostLevel(HWND hwnd, int level);
// 整窗透明度（0–1），对应分层窗口的 SetLayeredWindowAttributes(LWA_ALPHA)。
void SetHostAlpha(HWND hwnd, float alpha);

// 毛玻璃背景（DeviceResources::SetBackdrop 用）：内容视图下面的 NSVisualEffectView，填充客户区坐标里的
// 圆角矩形 rect（point）。width/height 为 0 或 opacity 为 0 时隐藏。dark 选择深色材质。
// 给了 glassTint 时改用系统的液态玻璃（NSGlassEffectView），a 是染色的不透明度；低于 macOS 26 仍画毛玻璃。
struct HostGlassTint
{
    float r, g, b, a;
};
void SetHostBackdrop(HWND hwnd, float x, float y, float width, float height, float radius, bool dark, float opacity,
                     const HostGlassTint *glassTint = nullptr);
// 系统有没有液态玻璃（macOS 26 起，且编译时的 SDK 也带这个接口）。
bool LiquidGlassAvailable();

// 窗口所在屏幕的 backing scale（物理像素 / point）。
double HostBackingScale(HWND hwnd);

// 把窗口当前的内容（客户区，按 backing scale 的物理像素）渲染成 PNG：截图核对用，不需要屏幕录制权限。
bool SnapshotHostWindow(HWND hwnd, const char *pngPath);

// 剪贴板（NSPasteboard 的纯文本），对应参考实现里 OpenClipboard / SetClipboardData(CF_UNICODETEXT) 的用法。
bool CopyTextToPasteboard(const std::wstring &text);
std::wstring ReadPasteboardText();

// 逻辑键值（VK_*）对应的 macOS 键码（kVK_*）；没有对应键时返回 -1。合成按键事件（CGEvent）用。
int MacKeyCodeFromVirtualKey(UINT virtualKey);

// 消息循环：独立 app（设置、demo）用。PostQuitMessage 让它返回，返回值是 PostQuitMessage 的参数。
// 在已经运行的 NSApplication 里（输入法进程）不要调用它。
int RunMessageLoop();
} // namespace msimeui::mac
