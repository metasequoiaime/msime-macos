#pragma once

// window 模块的 macOS 平台胶水（实现在 window_platform_mac.mm）。纯 C++ 接口，全部只在主线程调用
// （QueryFocusedCaretRect 除外，见下）。坐标是左上原点、Y 向下的全局屏幕坐标（point），见 docs/PORTING.md。
//
// 参考实现里这些能力分散在 Win32 / DWM / WinEvent / 低级钩子 / MSAA / UIA 上：
//   MonitorFromPoint / MonitorFromWindow / GetMonitorInfo      → ScreenAreasForPoint / ScreenAreasForRect / IsRectOnAnyScreen
//   GetForegroundWindow / GetWindowThreadProcessId            → FrontmostApplicationPid / FrontmostWindowToken
//   DWMWA_CLOAK / DWMWA_CLOAKED                                → SetHostCloaked / IsHostCloaked（alpha 0 + 鼠标穿透）
//   SetWinEventHook(EVENT_SYSTEM_FOREGROUND)                   → StartForegroundObserver（NSWorkspace 激活通知）
//   WM_SETTINGCHANGE("ImmersiveColorSet") / WM_DISPLAYCHANGE   → StartSystemObservers
//   SetWindowsHookEx(WH_MOUSE_LL)                              → StartGlobalMouseDownMonitor（NSEvent 全局监视）
//   SetWindowsHookEx(WH_KEYBOARD_LL)                           → StartGlobalKeyTap（已获辅助功能授权时的 CGEventTap）
//   MSAA / UIA 光标查询                                         → QueryFocusedCaretRect（AXUIElement）

#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

// 参考实现 SetTimer / SetCoalescableTimer 的取值范围（USER_TIMER_MINIMUM / USER_TIMER_MAXIMUM）。
inline constexpr unsigned kUserTimerMinimumMs = 0x0000000A;
inline constexpr unsigned kUserTimerMaximumMs = 0x7FFFFFFF;

// wstring 在 macOS 上是 UTF-32（docs/PORTING.md），不会出现代理对；这两个判断保留参考实现按 UTF-16 码元
// 数字符的写法（IS_HIGH_SURROGATE / IS_LOW_SURROGATE），对码点恒为 false。
inline bool IsUtf16HighSurrogate(wchar_t ch)
{
    return ch >= 0xD800 && ch <= 0xDBFF;
}
inline bool IsUtf16LowSurrogate(wchar_t ch)
{
    return ch >= 0xDC00 && ch <= 0xDFFF;
}

namespace WindowPlatform
{
// ---- 系统设置 ----

// 「辅助功能 → 显示 → 降低透明度」。参考实现读「个性化 → 颜色 → 透明效果」。
bool ShouldReduceTransparency();

// ---- 屏幕 ----

// 离 pt 最近的屏幕的整屏区域与可见区域（去掉菜单栏与 Dock）。没有屏幕时返回 false。
bool ScreenAreasForPoint(POINT pt, RECT *frame, RECT *work);
// 与 rect 重叠最多的屏幕（都不重叠时取离中心最近的）。
bool ScreenAreasForRect(const RECT &rect, RECT *frame, RECT *work);
// 离 pt 最近的屏幕的序号（NSScreen.screens 的顺序），用来比较两个点是否在同一块屏幕上。
int ScreenIndexForPoint(POINT pt);
// rect 是否与任意一块屏幕相交（对应 MonitorFromWindow(MONITOR_DEFAULTTONULL) != nullptr）。
bool IsRectOnAnyScreen(const RECT &rect);
// 前台 app 最前面的普通窗口所在屏幕；取不到时用主屏。
bool FrontmostWindowScreenAreas(RECT *frame, RECT *work);

// ---- 前台 app ----

// 前台 app 的 pid（NSWorkspace.frontmostApplication）；没有时为 0。
std::int32_t FrontmostApplicationPid();
// 前台 app 的 bundle id（UTF-8）；没有时为空。
std::string FrontmostApplicationBundleId();
// 「前台窗口」的身份：pid << 32 | 前台 app 最前面的普通层窗口号（CGWindowList，不需要权限）。
// 只拿来比较是否变化，对应参考实现里的 GetForegroundWindow() 句柄比较。
std::uint64_t FrontmostWindowToken();

// ---- 宿主窗口 ----

// DWM cloak 的对应物：窗口保持「显示」（IsWindowVisible 仍为真、仍在屏幕上），但 alpha 为 0、鼠标穿透。
// 解除时恢复 SetHostBaseAlpha 设下的透明度与原本的鼠标穿透设置。
void SetHostCloaked(HWND hwnd, bool cloaked);
bool IsHostCloaked(HWND hwnd);
// 分层窗口的 SetLayeredWindowAttributes(LWA_ALPHA) 对应物（0–255）；cloak 期间只记下，解除时生效。
void SetHostBaseAlpha(HWND hwnd, std::uint8_t alpha);
// 宿主创建时的鼠标穿透（WS_EX_TRANSPARENT）。
void SetHostBaseIgnoresMouse(HWND hwnd, bool ignore);
// 让宿主立刻在 drawRect: 里重画（InvalidateRect + UpdateWindow）。macOS 上渲染目标只在 WM_PAINT 期间出图，
// presenter 的 Present() 在 WM_PAINT 之外调用时改走这里。
void PaintHostNow(HWND hwnd);
// 窗口层级、所有桌面空间可见等 IME 小窗口的公共设置（创建后调用一次）。
// 旧版用 frame autosave 记下的工具栏位置：有就套到窗口上并删掉这条旧记录，返回是否套用了。
bool TakeLegacyFloatingToolbarFrame(HWND hwnd);
void ConfigureImeHostPanel(HWND hwnd, bool shadow);
// 宿主当前是否在屏幕上（orderFront 了，且没有被 cloak）。
bool IsHostOnScreen(HWND hwnd);

// ---- 观察者（回调都在主线程） ----

void StartForegroundObserver(std::function<void()> onForegroundChanged);
void StopForegroundObserver();
// 系统深浅色切换（AppleInterfaceThemeChangedNotification）与屏幕参数变化（分辨率 / 屏幕增减）。
void StartSystemObservers(std::function<void()> onAppearanceChanged, std::function<void()> onDisplayChanged);
void StopSystemObservers();
// 全局鼠标按下（左 / 右键，屏幕坐标）。本进程窗口上的点击不会报告（NSEvent 全局监视的语义），
// 这正好对应参考实现里「点在菜单外面就关菜单」：本进程自己的窗口由各自的窗口过程处理。
void StartGlobalMouseDownMonitor(std::function<void(POINT)> onMouseDown);
void StopGlobalMouseDownMonitor();
bool IsGlobalMouseDownMonitorActive();

// 全局按键（只有本进程已获辅助功能授权时才装得上，不会弹授权框）。回调返回 true 表示吃掉这个键。
// vk 是参考实现的逻辑键值（'A'–'Z'、'0'–'9'、VK_CAPITAL）；win 对应 Command。
struct GlobalKeyEvent
{
    UINT vk = 0;
    bool keyDown = true;
    bool ctrl = false;
    bool alt = false;
    bool shift = false;
    bool win = false;
};
bool StartGlobalKeyTap(std::function<bool(const GlobalKeyEvent &)> onKey);
void StopGlobalKeyTap();
bool IsGlobalKeyTapActive();

// Caps Lock 当前状态（CGEventSourceFlagsState）。任何线程都可调用。
bool IsCapsLockOn();

// ---- 光标兜底 ----

// 经辅助功能 API 读 pid 进程里获得焦点的文本元素的插入点矩形（AXBoundsForRange）；没有授权或取不到时返回
// false。会跨进程同步调用，可能被宿主卡住：在后台线程调用（caret_fallback.cpp 的工作线程）。
// trace 只记各步状态与坐标，不含文本。
bool QueryFocusedCaretRect(std::int32_t pid, RECT *caretRect, std::wstring *trace);
} // namespace WindowPlatform
