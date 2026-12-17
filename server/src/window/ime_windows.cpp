#include "global/globals.h"
#include "config/ime_config.h"
#include "ipc/ipc.h"
#include "ime_windows.h"
#include "window/candidate_presenter.h"
#include "window/floating_toolbar_presenter.h"
#include "window/tray_menu_presenter.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <fmt/xchar.h>
#include "utils/window_utils.h"
#include "ipc/event_listener.h"
#include "window_hook.h"
#include "window/caret_state_indicator.h"
#include "window/caret_state_indicator_policy.h"
#include "log/candidate_diag_log.h"
#include "window/mac/window_platform_mac.h"
#include "window/window_bridge_mac.h"
#include "msimeui/mac/HostWindow.h"
#include "ime_service.h"
#include "platform/mac/main_thread.h"
#include <atomic>
#include <map>
#include <mutex>
#include "window/ime_windows_internal.h"

using namespace ime_windows_detail;

namespace
{
constexpr wchar_t kImmersiveColorSet[] = L"ImmersiveColorSet";
} // namespace

namespace ime_windows_detail
{
bool g_is_ime_active = false;
int g_last_placed_caret_x = Global::INVALID_Y;
int g_last_placed_caret_y = Global::INVALID_Y;
bool g_candidate_session_anchor_valid = false;
POINT g_candidate_session_anchor{};
// SetWindowPos on the candidate host can synchronously deliver WM_DPICHANGED on
// the same call stack (hide, cross-monitor moves). Applying the suggested rect
// from that handler races the hide and can recurse until the UI thread stalls —
// seen when switching apps.
int g_candidate_dpi_change_suppress_count = 0;

// macOS：系统深浅色切换（AppleInterfaceThemeChangedNotification）由 CreateImeWindows 装的观察者转成
// 同样的 WM_SETTINGCHANGE("ImmersiveColorSet") 发给各个宿主，窗口过程照参考实现处理。
// WM_SETTINGCHANGE lParam points to "ImmersiveColorSet" when the user flips
// the Windows app light/dark theme. The presenters own their colors, so they
// have to be told.
bool IsSystemLightDarkToggle(UINT message, LPARAM lParam)
{
    return message == WM_SETTINGCHANGE && lParam != 0 &&
           std::wcscmp(reinterpret_cast<const wchar_t *>(lParam), kImmersiveColorSet) == 0;
}

// The small-window hosts start shown but DWM-cloaked, and every hide of the
// candidate window is a cloak as well: each presenter uncloaks its host when it
// actually has something to show.
// macOS：没有 DWM cloak。对应物是「窗口仍 orderFront 着、alpha 为 0、鼠标穿透」（window/mac/window_platform_mac.h），
// 与 cloak 一样不改变 IsWindowVisible，也不需要窗口重新进入屏幕。
void SetHostWindowCloaked(HWND hwnd, bool cloaked)
{
    if (!hwnd)
    {
        return;
    }
    WindowPlatform::SetHostCloaked(hwnd, cloaked);
    if (hwnd == ::global_hwnd)
    {
        CAND_DIAG_LOGF(L"candidate-frame cloak requested={} actual={} tick={}", cloaked, IsHostWindowCloaked(hwnd),
                       GetTickCount64());
    }
}

// A cloaked host is still "visible" to IsWindowVisible and still reports its
// rect to window enumeration, so the trace has to distinguish the two.
bool IsHostWindowCloaked(HWND hwnd)
{
    return hwnd && WindowPlatform::IsHostCloaked(hwnd);
}
} // namespace ime_windows_detail

namespace
{
// A host can be fully transparent while every ordinary check says it is fine.
// Record cloak, screen membership and alpha together so a blank window can be
// attributed instead of guessed at.
// macOS：没有 DWM 的 cloak 来源与分层窗口属性；记录本模块的 cloak、是否在某块屏幕上与层级。
std::wstring DescribeHostWindowState(HWND hwnd)
{
    if (!hwnd)
    {
        return L"host=none";
    }

    RECT window_rect{};
    GetWindowRect(hwnd, &window_rect);
    RECT client_rect{};
    GetClientRect(hwnd, &client_rect);
    const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);

    return fmt::format(L"rect=({},{},{}x{}) client={}x{} on_monitor={} visible={} cloaked={} ex_topmost={}",
                       window_rect.left, window_rect.top, window_rect.right - window_rect.left,
                       window_rect.bottom - window_rect.top, client_rect.right, client_rect.bottom,
                       WindowPlatform::IsRectOnAnyScreen(window_rect), IsWindowVisible(hwnd) != FALSE,
                       IsHostWindowCloaked(hwnd) ? L"yes" : L"no", (ex_style & WS_EX_TOPMOST) != 0);
}

} // namespace

namespace ime_windows_detail
{
std::wstring DescribeFloatingToolbarHostState()
{
    return DescribeHostWindowState(::global_hwnd_ftb);
}
} // namespace ime_windows_detail

void SetCandidateHostCloaked(bool cloaked)
{
    SetHostWindowCloaked(::global_hwnd, cloaked);
}

std::wstring DescribeCandidateHostState()
{
    return fmt::format(L"logical_shown={} {}", ::is_global_wnd_cand_shown, DescribeHostWindowState(::global_hwnd));
}

std::wstring DescribeTrayMenuHostState()
{
    return DescribeHostWindowState(::global_hwnd_menu);
}

namespace
{

// Shown on a real monitor but DWM-cloaked: the user sees nothing until the
// presenter uncloaks the host for its first real show.
void ShowHostWindowCloaked(HWND hwnd)
{
    if (!hwnd)
    {
        return;
    }
    SetHostWindowCloaked(hwnd, true);
    ShowWindow(hwnd, SW_SHOWNA);
    UpdateWindow(hwnd);
}
} // namespace

void ApplyConfiguredInputScheme()
{
    FanyNamedPipe::EnqueueReloadInputSessionTask();
    UpdateFtbInputModeState(GetActiveInputMode() == "japanese" ? 1 : 0);
    BroadcastConfiguredInputModeState();
}

void ApplyConfiguredShuangpinSchema()
{
    FanyNamedPipe::EnqueueReloadInputSessionTask();
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::MicrosoftShuangpinChanged,
                                           IsConfiguredShuangpinSemicolonFinal() ? L"1" : L"0");
}

LRESULT RegisterCandidateWindowMessage()
{
    // macOS：没有 RegisterWindowMessage（参考实现靠它在进程间约定消息号）；输入法进程内用固定的私有编号，
    // 与 defines/defines.h 里 WM_USER + 1xx 的那一段错开。
    WM_SHOW_MAIN_WINDOW = WM_USER + 0x300;
    WM_HIDE_MAIN_WINDOW = WM_USER + 0x301;
    WM_MOVE_CANDIDATE_WINDOW = WM_USER + 0x302;
    return 0;
}

namespace
{
// 本模块建的四个宿主是否还活着：ImeWindowPostMessage 可能在任何线程上调用，不能碰 msimeui 的窗口表。
std::atomic<bool> g_ime_windows_alive{false};
std::atomic<HWND> g_cand_handle{nullptr};
std::atomic<HWND> g_menu_handle{nullptr};
std::atomic<HWND> g_ftb_handle{nullptr};
std::atomic<HWND> g_caret_state_handle{nullptr};

// PeekMessage 的对应物：经 ImeWindowPostMessage 投递、还没执行的消息个数（按窗口 + 消息号）。
std::mutex g_pending_mutex;
std::map<std::pair<HWND, UINT>, int> g_pending_posts;

void AdjustPending(HWND hwnd, UINT message, int delta)
{
    std::lock_guard lock(g_pending_mutex);
    int &count = g_pending_posts[{hwnd, message}];
    count += delta;
    if (count <= 0)
    {
        g_pending_posts.erase({hwnd, message});
    }
}

bool IsImeHostHandle(HWND hwnd)
{
    return hwnd != nullptr && (hwnd == g_cand_handle.load() || hwnd == g_menu_handle.load() ||
                               hwnd == g_ftb_handle.load() || hwnd == g_caret_state_handle.load());
}

// 随消息转交的堆对象：消息没送到窗口过程（窗口已销毁）时由这里释放。
void ReleasePostedPayload(UINT message, LPARAM lParam)
{
    if (message == WM_SHOW_CARET_STATE)
        delete reinterpret_cast<CaretStateIndicator::ShowRequest *>(lParam);
    else if (message == WM_MOVE_CARET_STATE)
        delete reinterpret_cast<POINT *>(lParam);
    else if (message == WM_LANGBAR_RIGHTCLICK)
        delete reinterpret_cast<RECT *>(lParam);
    else if (message == WM_COMMIT_CANDIDATE_AT)
        delete reinterpret_cast<std::wstring *>(lParam);
}

HWND CreateImeHostWindow(DWORD exStyle, const wchar_t *title, int x, int y, int width, int height)
{
    // macOS：WS_EX_NOACTIVATE / WS_EX_TOOLWINDOW → 非激活 NSPanel（不抢焦点）；WS_EX_TOPMOST 让它从一开始就在
    // 弹出菜单层级（参考实现先不置顶、第一次显示时分阶段提到 HWND_TOPMOST，见 small_windows.cpp；那一套仍在，
    // 只是 macOS 上普通层级的非激活面板会被前台 app 的窗口盖住，所以创建时就给层级）。
    HWND hwnd = msimeui::mac::CreateHostWindow(exStyle | WS_EX_TOPMOST, title, WS_POPUP, x, y, width, height, nullptr,
                                               WndProc, nullptr);
    if (hwnd)
    {
        WindowPlatform::ConfigureImeHostPanel(hwnd, false);
        WindowPlatform::SetHostBaseIgnoresMouse(hwnd, (exStyle & WS_EX_TRANSPARENT) != 0);
    }
    return hwnd;
}

void BroadcastToImeHosts(UINT message, WPARAM wParam, LPARAM lParam)
{
    for (HWND hwnd : {::global_hwnd, ::global_hwnd_menu, ::global_hwnd_ftb, ::global_hwnd_caret_state})
    {
        if (hwnd && IsWindow(hwnd))
        {
            SendMessageW(hwnd, message, wParam, lParam);
        }
    }
}

// 参考实现 CreateCandidateWindow 里建窗之后的部分（定时器、钩子），拆出来给 CreateImeWindows 用。
void StartImeWindowServices(HWND hwnd_cand)
{
    /* 监听文本配置文件变化，并同步到运行中的候选框。Settings 已是独立进程。 */
    SetTimer(hwnd_cand, TIMER_ID_CONFIG_SYNC, 300, nullptr);

    //
    // 注册一下全局钩子
    //
    // macOS：低级键盘钩子 → 已获辅助功能授权时的 CGEventTap（window_hook.cpp）；Caps Lock 直接读系统状态。
    InitServerCapsLockState();
    InstallServerKeyboardHook();

    // macOS：SetWinEventHook(EVENT_SYSTEM_FOREGROUND) → NSWorkspace 的「app 被激活」通知。
    WindowPlatform::StartForegroundObserver([] { OnForegroundApplicationChanged(); });
    // WM_SETTINGCHANGE("ImmersiveColorSet") / WM_DISPLAYCHANGE 的来源。
    WindowPlatform::StartSystemObservers(
        [] { BroadcastToImeHosts(WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(kImmersiveColorSet)); },
        [] { BroadcastToImeHosts(WM_DISPLAYCHANGE, 0, 0); });

    // UIPI filters this hook for windows of higher integrity, so a focused Task
    // Manager or an elevated console never reports a foreground change. Poll as
    // the fallback; the event above stays the fast path for everything else.
    // macOS：通知不会漏，但轮询顺带覆盖「同一 app 换了前台窗口」与 Caps Lock 的变化（window_hook.cpp）。
    if (::global_hwnd_ftb && IsWindow(::global_hwnd_ftb))
    {
        SetTimer(::global_hwnd_ftb, TIMER_ID_FTB_FOREGROUND_POLL, kFloatingToolbarForegroundPollMs, nullptr);
    }
}
} // namespace

bool CreateImeWindows()
{
    if (g_ime_windows_alive.load())
    {
        return true;
    }
    // PlaceResizedHost 必须能读到上次拖动后的外框，否则每次重新布局都从 (0, 0) 开始。
    SetWindowUtilsHwndHooks({[](HWND hwnd, RECT &rect) { return GetWindowRect(hwnd, &rect) != FALSE; },
                             msimeui::mac::IsCaptionDragging});
    RegisterCandidateWindowMessage();

    //
    // 候选框窗口
    // Create on a real monitor and show while DWM-cloaked; the presenter sizes
    // and uncloaks it on the first show.
    //
    DWORD dwExStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    FLOAT scale = GetForegroundWindowScale();
    const int candWidth = (std::max)(8, static_cast<int>(32 * scale));
    const int candHeight = (std::max)(8, static_cast<int>(32 * scale));

    HWND hwnd_cand = CreateImeHostWindow(dwExStyle, lpWindowNameCand, 100, 100, candWidth, candHeight);
    if (!hwnd_cand)
    {
        return false;
    }

    ::global_hwnd = hwnd_cand;
    g_cand_handle.store(hwnd_cand);
    CandidatePresenter::Instance().Bind(hwnd_cand);
    CAND_DIAG_LOGF(L"candidate host created {}", DescribeCandidateHostState());

    //
    // 任务栏托盘区的菜单窗口
    //
    HWND hwnd_menu = CreateImeHostWindow(dwExStyle, lpWindowNameMenu, 200, 200,
                                         static_cast<int>((::MENU_WINDOW_WIDTH)*scale),
                                         static_cast<int>((::MENU_WINDOW_HEIGHT * 2) * scale));
    if (!hwnd_menu)
    {
        return false;
    }
    ::global_hwnd_menu = hwnd_menu;
    g_menu_handle.store(hwnd_menu);
    TrayMenuPresenter::Instance().Bind(hwnd_menu);

    //
    // floating toolbar 窗口
    //
    ::FTB_WND_WIDTH = ConfiguredFloatingToolbarWidth();
    ::FTB_WND_HEIGHT = ConfiguredFloatingToolbarHeight();
    MonitorCoordinates ftbMonitor = GetMainMonitorCoordinates();
    const int ftbShadowWidth = GetConfiguredFloatingToolbarShadow() ? ::FTB_WND_SHADOW_WIDTH : 0;
    const int ftbWidth = static_cast<int>((::FTB_WND_WIDTH + ftbShadowWidth) * scale);
    const int ftbHeight = static_cast<int>((::FTB_WND_HEIGHT + ftbShadowWidth) * scale);
    const int ftbTaskbarHeight = GetTaskbarHeight();
    const int ftbCornerInset = static_cast<int>(std::lround(10.0 * static_cast<double>(scale > 0 ? scale : 1.0f)));
    const int ftbX = ftbMonitor.right - ftbWidth - ftbCornerInset;
    const int ftbY = ftbMonitor.bottom - ftbHeight - ftbTaskbarHeight - ftbCornerInset;
    // The caret badge is optional: without its window every post is a no-op,
    // so a creation failure must not take the input windows down with it.
    HWND hwnd_caret_state =
        CreateImeHostWindow(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                            lpWindowNameCaretState, 0, 0, 1, 1);
    if (hwnd_caret_state)
    {
        ::global_hwnd_caret_state = hwnd_caret_state;
        g_caret_state_handle.store(hwnd_caret_state);
        // SetLayeredWindowAttributes(hwnd, 0, 245, LWA_ALPHA)
        WindowPlatform::SetHostBaseAlpha(hwnd_caret_state, 245);
        ShowWindow(hwnd_caret_state, SW_HIDE);
    }

    HWND hwnd_ftb = CreateImeHostWindow(dwExStyle, lpWindowNameFtb, ftbX, ftbY, ftbWidth, ftbHeight);
    if (!hwnd_ftb)
    {
        return false;
    }
    ::global_hwnd_ftb = hwnd_ftb;
    g_ftb_handle.store(hwnd_ftb);
    g_ime_windows_alive.store(true);
    FanyNamedPipe::RegisterStatusSnapshotWindow(hwnd_ftb);
    FloatingToolbarPresenter::Instance().Bind(hwnd_ftb);

    // server-core 的进程内配置通知（参考实现是 PostMessage 给候选窗的 WM_APPLY_IME_CONFIG /
    // WM_APPLY_IME_INPUT_SCHEME / WM_REFRESH_CHARACTER_SET / WM_CLS_DICT_CACHE）。回调已在主线程上。
    SetImeServerWindowMessageSink([](UINT message, WPARAM wParam) {
        if (::global_hwnd && IsWindow(::global_hwnd))
        {
            SendMessageW(::global_hwnd, message, wParam, 0);
        }
    });

    // A client can activate while the pipe server is already listening but this
    // window does not exist yet, which is the race that leaves the toolbar
    // hidden after a server restart. (macOS：main.cpp 在 CreateImeWindows 之后调
    // ReplayDeferredClientActivation。)

    // Cloaked show: the hosts are on a real monitor but invisible to the user
    // until their presenters uncloak them.
    ShowHostWindowCloaked(hwnd_cand);
    ShowHostWindowCloaked(hwnd_menu);
    ShowHostWindowCloaked(hwnd_ftb);
    ApplyConfiguredFloatingToolbarVisibility(L"startup");
    UpdateWindow(hwnd_ftb);

    msimeui::mac::EnableManualCaptionDrag(hwnd_ftb);
    WindowPlatform::RestoreFloatingToolbarFrame(hwnd_ftb);
    StartImeWindowServices(hwnd_cand);
    return true;
}

void DestroyImeWindows()
{
    if (!g_ime_windows_alive.exchange(false))
    {
        return;
    }
    SetImeServerWindowMessageSink({});
    UninstallServerKeyboardHook();
    SetWindowUtilsHwndHooks({});
    WindowPlatform::StopGlobalMouseDownMonitor();
    WindowPlatform::StopForegroundObserver();
    WindowPlatform::StopSystemObservers();
    const HWND hosts[] = {::global_hwnd_caret_state, ::global_hwnd_menu, ::global_hwnd_ftb, ::global_hwnd};
    g_cand_handle.store(nullptr);
    g_menu_handle.store(nullptr);
    g_ftb_handle.store(nullptr);
    g_caret_state_handle.store(nullptr);
    for (HWND hwnd : hosts)
    {
        if (hwnd && IsWindow(hwnd))
        {
            ShowWindow(hwnd, SW_HIDE);
        }
    }
    ::is_global_wnd_cand_shown = false;
    Global::SetCandidateWindowRenderedVisible(false);
    // presenter 是进程级单例，持有这些宿主；不销毁宿主窗口，只把它们藏起来并断开全局句柄（StopImeService 之后
    // 进程马上退出，或下一次 StartImeService 不会再建一套）。
    ::global_hwnd = nullptr;
    ::global_hwnd_menu = nullptr;
    ::global_hwnd_ftb = nullptr;
    ::global_hwnd_caret_state = nullptr;
}

BOOL ImeWindowPostMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == 0 || !g_ime_windows_alive.load() || !IsImeHostHandle(hwnd))
    {
        return FALSE;
    }
    AdjustPending(hwnd, message, +1);
    msime::mac::PostToMainThread([hwnd, message, wParam, lParam] {
        AdjustPending(hwnd, message, -1);
        if (!g_ime_windows_alive.load() || !IsImeHostHandle(hwnd) || !IsWindow(hwnd))
        {
            ReleasePostedPayload(message, lParam);
            return;
        }
        SendMessageW(hwnd, message, wParam, lParam);
    });
    return TRUE;
}

BOOL ImeWindowIsWindow(HWND hwnd)
{
    return g_ime_windows_alive.load() && IsImeHostHandle(hwnd) ? TRUE : FALSE;
}

bool HasPendingImeWindowMessage(HWND hwnd, UINT message)
{
    std::lock_guard lock(g_pending_mutex);
    const auto it = g_pending_posts.find({hwnd, message});
    return it != g_pending_posts.end() && it->second > 0;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_SHOWWINDOW && hwnd == ::global_hwnd)
    {
        CAND_DIAG_LOGF(L"host WM_SHOWWINDOW showing={} reason={} {}", wParam != FALSE,
                       static_cast<unsigned long long>(lParam), DescribeCandidateHostState());
    }

    if (message == WM_APPLY_IME_CONFIG || message == WM_APPLY_IME_INPUT_SCHEME)
    {
        if (hwnd != ::global_hwnd && ::global_hwnd && IsWindow(::global_hwnd))
        {
            PostMessageW(::global_hwnd, message, wParam, lParam);
            return 0;
        }
    }

    /* 候选窗口 */
    if (hwnd == ::global_hwnd)
    {
        return WndProcCandWindow(hwnd, message, wParam, lParam);
    }

    /* tray icon 菜单窗口 */
    if (hwnd == ::global_hwnd_menu)
    {
        return WndProcMenuWindow(hwnd, message, wParam, lParam);
    }

    /* floating toolbar 窗口 */
    if (hwnd == ::global_hwnd_ftb)
    {
        return WndProcFtbWindow(hwnd, message, wParam, lParam);
    }
    if (hwnd == ::global_hwnd_caret_state)
    {
        return WndProcCaretStateWindow(hwnd, message, wParam, lParam);
    }

    return DefWindowProc(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK WndProcCaretStateWindow(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (IsSystemLightDarkToggle(message, lParam))
    {
        // The palette follows the next Show; a stale badge simply goes away.
        CaretStateIndicator::Hide(hwnd);
        ::is_global_wnd_caret_state_shown = false;
        return 0;
    }

    switch (message)
    {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_PAINT:
        CaretStateIndicator::Paint(hwnd);
        return 0;
    case WM_TIMER:
        if (CaretStateIndicator::HandleTimer(hwnd, wParam))
        {
            ::is_global_wnd_caret_state_shown = false;
            return 0;
        }
        break;
    case WM_SHOW_CARET_STATE: {
        std::unique_ptr<CaretStateIndicator::ShowRequest> request(
            reinterpret_cast<CaretStateIndicator::ShowRequest *>(lParam));
        if (!request ||
            !FanyImeUi::ShouldShowCaretStateIndicator(GetConfiguredCaretStateIndicatorEnabled(), g_is_ime_active,
                                                      request->uiLess, request->caret.x, request->caret.y) ||
            IsForegroundD3DExclusiveFullscreen())
        {
            CaretStateIndicator::Hide(hwnd);
            ::is_global_wnd_caret_state_shown = false;
            return 0;
        }
        const bool topmost = EnsureSmallWindowsTopmost(L"show-caret-state");
        ::is_global_wnd_caret_state_shown = CaretStateIndicator::Show(hwnd, request->badge, request->caret, topmost);
        return 0;
    }
    case WM_MOVE_CARET_STATE: {
        std::unique_ptr<POINT> caret(reinterpret_cast<POINT *>(lParam));
        if (::is_global_wnd_caret_state_shown &&
            (!caret || !FanyImeUi::IsUsableCaretAnchor(caret->x, caret->y) ||
             !CaretStateIndicator::Reposition(hwnd, *caret, EnsureSmallWindowsTopmost(L"move-caret-state"))))
        {
            CaretStateIndicator::Hide(hwnd);
            ::is_global_wnd_caret_state_shown = false;
        }
        return 0;
    }
    case WM_HIDE_CARET_STATE:
        CaretStateIndicator::Hide(hwnd);
        // Posted messages are FIFO. Do not discard shows queued after this
        // hide: they belong to a newer state switch on the same UI thread.
        ::is_global_wnd_caret_state_shown = false;
        return 0;
    case WM_NCDESTROY:
        // macOS：还在路上的 WM_SHOW_CARET_STATE / WM_MOVE_CARET_STATE 由 ImeWindowPostMessage 在发现窗口已不在时
        // 释放（参考实现在这里用 PeekMessage 取出来删）。
        ::global_hwnd_caret_state = nullptr;
        return DefWindowProc(hwnd, message, wParam, lParam);
    }
    return DefWindowProc(hwnd, message, wParam, lParam);
}
