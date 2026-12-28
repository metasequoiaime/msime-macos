// 悬浮工具栏宿主：按配置计算尺寸、拖动后收回可见屏幕、随 DPI 重新布局与放置、
// 显隐决策与自动隐藏，以及 WndProcFtbWindow。
#include "window/ime_windows_internal.h"
#include "global/globals.h"
#include "config/ime_config.h"
#include "ipc/ipc.h"
#include "ipc/inproc_transport.h"
#include "ime_windows.h"
#include "window/floating_toolbar_presenter.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include "platform/mac/screen_coords.h"
#include <algorithm>
#include <utility>
#include <cmath>
#include <cwchar>
#include <filesystem>
#include <string>
#include <fmt/xchar.h>
#include "utils/window_utils.h"
#include "window/floating_toolbar_visibility_policy.h"
#include "log/ftb_diag_log.h"
#include "window/mac/window_platform_mac.h"
#include "window/window_hook.h"
#include <unistd.h>

using namespace ime_windows_detail;

namespace ime_windows_detail
{
int ConfiguredFloatingToolbarWidth()
{
    const FloatingToolbarItemsConfig &items = GetConfiguredFloatingToolbarItems();
    const int optional_item_count = static_cast<int>(items.fullwidth) + static_cast<int>(items.punctuation) +
                                    static_cast<int>(items.character_set) + static_cast<int>(items.emoji) +
                                    static_cast<int>(items.screen_keyboard) + static_cast<int>(items.handwriting) +
                                    static_cast<int>(items.settings);
    // 59 DIPs covers the drag handle, divider, borders, mandatory CN/EN button and
    // container padding. Each optional button adds 24 DIPs plus the 6-DIP gap.
    // User scale/font_size multiply the design size independently of system DPI.
    const double userScale = GetConfiguredFloatingToolbarScale();
    const double fontFactor = static_cast<double>(GetConfiguredFloatingToolbarFontSize()) / 24.0;
    return static_cast<int>(std::lround((59 + optional_item_count * 30) * userScale * fontFactor));
}

int ConfiguredFloatingToolbarHeight()
{
    const double userScale = GetConfiguredFloatingToolbarScale();
    const double fontFactor = static_cast<double>(GetConfiguredFloatingToolbarFontSize()) / 24.0;
    return static_cast<int>(std::lround(35.0 * userScale * fontFactor));
}

bool FloatingToolbarItemsEqual(const FloatingToolbarItemsConfig &left, const FloatingToolbarItemsConfig &right)
{
    return left.fullwidth == right.fullwidth && left.punctuation == right.punctuation &&
           left.character_set == right.character_set && left.emoji == right.emoji &&
           left.screen_keyboard == right.screen_keyboard && left.handwriting == right.handwriting &&
           left.settings == right.settings;
}
} // namespace ime_windows_detail

namespace
{
// Transparent shadow margin that may hang off a screen edge, so the visible bar
// can sit flush with it like the Windows language bar. ClipWindowToVisibleScreens
// then keeps that overhang from drawing or swallowing clicks over the taskbar.
RECT FloatingToolbarShadowInsetsPx(int hostWidthPx, int hostHeightPx, FLOAT scale)
{
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        return FloatingToolbarPresenter::Instance().ShadowInsetsPx(hostWidthPx, hostHeightPx, scale);
    }
    return {};
}

void ClipFloatingToolbarToVisibleScreens(HWND hwnd)
{
    ClipWindowToVisibleScreens(hwnd, ScreenArea::WorkArea);
}

// macOS：Dock 在屏幕底部时，visibleFrame 的下沿比看得见的 Dock 上边框高 1 point。让工具栏多放低 1 point，
// 描边就正好贴住 Dock。没有 Dock 的屏幕不放宽，免得描边伸出屏幕。
LONG DockEdgeOverlapPx(const RECT &rect)
{
    const POINT center{rect.left + (rect.right - rect.left) / 2, rect.top + (rect.bottom - rect.top) / 2};
    const auto work = msime::mac::WorkAreaForPoint(center.x, center.y);
    const auto monitor = msime::mac::MonitorAreaForPoint(center.x, center.y);
    return work.y + work.height < monitor.y + monitor.height ? 1 : 0;
}

void KeepFloatingToolbarInsideVisibleScreens(HWND hwnd)
{
    RECT rect{};
    if (!hwnd || !GetWindowRect(hwnd, &rect))
    {
        return;
    }

    // Pull the toolbar back on the monitor nearest to its center. Picking the
    // monitor with MonitorFromRect's largest intersection made a toolbar that
    // straddles a seam (mixed-DPI setups, or a secondary screen taller than the
    // primary) snap back to the screen it came from.
    const RECT before = rect;
    HMONITOR monitor = nullptr;
    RECT insets = FloatingToolbarShadowInsetsPx(rect.right - rect.left, rect.bottom - rect.top, GetWindowScale(hwnd));
    insets.bottom += DockEdgeOverlapPx(rect);
    if (!KeepRectOnVisibleScreens(rect, ScreenArea::WorkArea, &monitor, insets))
    {
        ClipFloatingToolbarToVisibleScreens(hwnd);
        return;
    }

    SetWindowPos(hwnd, nullptr, rect.left, rect.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ClipFloatingToolbarToVisibleScreens(hwnd);

    MonitorCoordinates work{};
    GetMonitorAreasFromHandle(monitor, nullptr, &work);
    FTB_DIAG_LOGF(L"ftb drag clamped from ({},{}) to ({},{}) work=({},{})-({},{})", before.left, before.top, rect.left,
                  rect.top, work.left, work.top, work.right, work.bottom);
}

// Record where the drag ended so the next start puts the toolbar back there.
// The bar's own top-left is stored, not the host's, so toggling the shadow
// margin between runs does not shift it.
void RememberFloatingToolbarPosition(HWND hwnd)
{
    RECT rect{};
    if (!hwnd || !GetWindowRect(hwnd, &rect))
    {
        return;
    }
    const RECT insets =
        FloatingToolbarShadowInsetsPx(rect.right - rect.left, rect.bottom - rect.top, GetWindowScale(hwnd));
    const int x = rect.left + insets.left;
    const int y = rect.top + insets.top;
    if (!SetConfiguredFloatingToolbarPosition(x, y))
    {
        FTB_DIAG_LOGF(L"ftb position save failed ({},{})", x, y);
    }
}

// Recompute FTB outer HWND from design DIPs * current DPI. Placement used to be
// SWP_NOSIZE-only, so a live display-scale change left the host stuck at the
// create-time physical size while the content grew.
//
// Keep the current top-left across activations, display changes and config reloads.
//
// scaleOverride>0: use that factor (WM_DPICHANGED's wParam) instead of
// GetWindowScale, which can briefly lag the message's new DPI.
//
// suggestedRect: WM_DPICHANGED's recommended placement (lParam). Windows
// computes it for the new DPI, keeping the toolbar under the cursor during a
// caption drag without flipping back and forth across the seam.
void LayoutFloatingToolbar(HWND hwnd, FLOAT scaleOverride = 0.0f,
                           const RECT *suggestedRect = nullptr)
{
    if (!hwnd)
    {
        return;
    }
    if (::FTB_CONTENT_WIDTH_DIP > 1.0 && ::FTB_CONTENT_HEIGHT_DIP > 1.0)
    {
        ::FTB_WND_WIDTH = static_cast<int>(std::ceil(::FTB_CONTENT_WIDTH_DIP));
        ::FTB_WND_HEIGHT = static_cast<int>(std::ceil(::FTB_CONTENT_HEIGHT_DIP));
    }
    else
    {
        ::FTB_WND_WIDTH = ConfiguredFloatingToolbarWidth();
        ::FTB_WND_HEIGHT = ConfiguredFloatingToolbarHeight();
    }
    FLOAT scale = scaleOverride > 0.0f ? scaleOverride : GetWindowScale(hwnd);
    if (scale <= 0.0f)
    {
        scale = 1.0f;
    }
    // Half-screen cap so content layout and HWND agree before show.
    HalfScreenDipLimits limits = QueryHalfScreenDipLimitsForHwnd(hwnd);
    if (scaleOverride > 0.0f)
    {
        if (suggestedRect)
        {
            // The host is about to land on the suggested rect's monitor.
            limits.monitor = QueryHalfScreenDipLimitsForPoint({suggestedRect->left, suggestedRect->top}).monitor;
        }
        const double monitorWidthPx = static_cast<double>((std::max)(1, limits.monitor.right - limits.monitor.left));
        const double monitorHeightPx = static_cast<double>((std::max)(1, limits.monitor.bottom - limits.monitor.top));
        limits.scale = scale;
        limits.maxWidthDip = (monitorWidthPx * 0.5) / static_cast<double>(scale);
        limits.maxHeightDip = (monitorHeightPx * 0.5) / static_cast<double>(scale);
    }
    ::FTB_WND_WIDTH =
        static_cast<int>(std::ceil(ClampWidthDipToHalfScreen(static_cast<double>(::FTB_WND_WIDTH), limits)));
    ::FTB_WND_HEIGHT =
        static_cast<int>(std::ceil(ClampHeightDipToHalfScreen(static_cast<double>(::FTB_WND_HEIGHT), limits)));
    // The presenter measures its shadow margin into the scene.
    const int width = static_cast<int>(std::ceil(::FTB_WND_WIDTH * static_cast<double>(scale)));
    const int height = static_cast<int>(std::ceil(::FTB_WND_HEIGHT * static_cast<double>(scale)));
    const RECT shadowInsets = FloatingToolbarShadowInsetsPx(width, height, scale);
    // Keep the visible bar anchored even when the shadow margins change.
    const POINT pos = PlaceResizedHost(hwnd, width, height, suggestedRect, shadowInsets,
                                       ::FTB_HOST_INSETS_VALID ? &::FTB_HOST_INSETS_PX : nullptr);
    // Never touch Z-order here: HWND_TOP would cover an open tray menu. Topmost
    // for the toolbar is owned by EnsureSmallWindowsTopmost / lazy pin order.
    SetLastError(0);
    const BOOL ok = SetWindowPos(hwnd, nullptr, pos.x, pos.y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    ::FTB_HOST_INSETS_PX = shadowInsets;
    ::FTB_HOST_INSETS_VALID = true;
    ClipFloatingToolbarToVisibleScreens(hwnd);
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().Present();
    }
    (void)ok;
}

void ScheduleFloatingToolbarDpiRemeasure(HWND hwnd)
{
    if (!hwnd)
    {
        return;
    }
    KillTimer(hwnd, TIMER_ID_FTB_DPI_REMEASURE);
    SetTimer(hwnd, TIMER_ID_FTB_DPI_REMEASURE, 1, nullptr);
}
} // namespace

// macOS：参考实现由启动定时器调 LayoutFloatingToolbar(hwnd, true)，取上次拖动记录的位置，没有就放右下角。
// 这里宿主创建时已在右下角、presenter 也已量好尺寸，只需把记录的位置套上去；之后的布局都保留当前左上角。
// 旧版用 NSWindow 的 frame autosave 记位置：配置里还没有记录时把它读出来写进配置，并删掉旧记录。
void PlaceFloatingToolbarOnScreen(HWND hwnd)
{
    if (!hwnd)
    {
        return;
    }
    int savedX = 0;
    int savedY = 0;
    if (GetConfiguredFloatingToolbarPosition(savedX, savedY))
    {
        RECT rect{};
        GetWindowRect(hwnd, &rect);
        // The saved point is the bar's top-left; the host starts one shadow
        // margin further up-left. The monitor it was on may be gone or smaller
        // now, so it is pulled back onto a visible screen after SetWindowPos.
        const RECT shadowInsets =
            FloatingToolbarShadowInsetsPx(rect.right - rect.left, rect.bottom - rect.top, GetWindowScale(hwnd));
        SetWindowPos(hwnd, nullptr, savedX - shadowInsets.left, savedY - shadowInsets.top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        KeepFloatingToolbarInsideVisibleScreens(hwnd);
    }
    else if (WindowPlatform::TakeLegacyFloatingToolbarFrame(hwnd))
    {
        KeepFloatingToolbarInsideVisibleScreens(hwnd);
        RememberFloatingToolbarPosition(hwnd);
    }
}

namespace
{

// Auto-hide state. All of it lives on the UI thread, like the applies.
// g_ftb_auto_hidden survives focus changes, IME activation and config syncs on
// purpose: only a toolbar-visible input state change or a settings change
// brings the toolbar back, otherwise every focus switch would re-show it.
bool g_ftb_auto_hidden = false;
// macOS：手动拖动（WM_ENTERSIZEMOVE）进行中，松手时记下位置。
bool g_ftb_user_drag = false;
bool g_ftb_auto_hide_armed = false;
bool g_ftb_auto_hide_fading = false;
ULONGLONG g_ftb_auto_hide_deadline = 0;
ULONGLONG g_ftb_auto_hide_fade_start = 0;

ULONGLONG FloatingToolbarAutoHideDelayMs()
{
    return static_cast<ULONGLONG>(GetConfiguredFloatingToolbarAutoHideDelay()) * 1000ULL;
}

void SetFloatingToolbarAlpha(BYTE alpha)
{
    // The host has no redirection surface, so the fade is drawn by the
    // presenter rather than applied as a layered-window alpha. A lost alpha
    // would leave an invisible toolbar, so every path that ends a fade puts
    // 255 back.
    FloatingToolbarPresenter::Instance().SetOpacity(static_cast<float>(alpha) / 255.0f);
}

// Set when a finished fade hid the host at alpha 0; the next show owes it 255.
bool g_ftb_alpha_cleared = false;

void RestoreFloatingToolbarAlpha()
{
    if (g_ftb_alpha_cleared)
    {
        g_ftb_alpha_cleared = false;
        SetFloatingToolbarAlpha(255);
    }
}

// GetCursorPos and GetWindowRect are both physical pixels under per-monitor-v2,
// so this needs no DPI conversion. Sampling the rect instead of tracking mouse
// messages also covers the caption drag area. A window region (an image-mode
// skin's shape, or the part left on screen) narrows it: the cursor over a
// clipped-away pixel is over whatever lies behind.
bool IsCursorOverFloatingToolbar()
{
    POINT cursor{};
    RECT rect{};
    if (!GetCursorPos(&cursor) || !GetWindowRect(::global_hwnd_ftb, &rect) || !PtInRect(&rect, cursor))
    {
        return false;
    }
    // macOS：没有 GetWindowRgn，形状直接问 presenter。
    return FloatingToolbarPresenter::Instance().ShapeContains({cursor.x - rect.left, cursor.y - rect.top});
}

void CancelFloatingToolbarAutoHideFade()
{
    if (!g_ftb_auto_hide_fading)
    {
        return;
    }
    KillTimer(::global_hwnd_ftb, TIMER_ID_FTB_AUTO_HIDE_FADE);
    g_ftb_auto_hide_fading = false;
    SetFloatingToolbarAlpha(255);
}

void DisarmFloatingToolbarAutoHide()
{
    if (!::global_hwnd_ftb)
    {
        return;
    }
    KillTimer(::global_hwnd_ftb, TIMER_ID_FTB_AUTO_HIDE);
    g_ftb_auto_hide_armed = false;
    CancelFloatingToolbarAutoHideFade();
}

// Starts a fresh countdown. Callers decide whether an already-running one
// should be restarted; a mere re-apply (focus change) keeps it running.
void ArmFloatingToolbarAutoHide()
{
    if (!::global_hwnd_ftb || !GetConfiguredFloatingToolbarAutoHide())
    {
        return;
    }
    CancelFloatingToolbarAutoHideFade();
    g_ftb_auto_hide_deadline = GetTickCount64() + FloatingToolbarAutoHideDelayMs();
    if (!g_ftb_auto_hide_armed)
    {
        SetTimer(::global_hwnd_ftb, TIMER_ID_FTB_AUTO_HIDE, kFloatingToolbarAutoHidePollMs, nullptr);
        g_ftb_auto_hide_armed = true;
    }
}

void PollFloatingToolbarAutoHide()
{
    if (!GetConfiguredFloatingToolbarAutoHide() || !IsWindowVisible(::global_hwnd_ftb))
    {
        DisarmFloatingToolbarAutoHide();
        return;
    }
    const ULONGLONG now = GetTickCount64();
    // Hover is interaction. A toolbar that is still cloaked would make the
    // hide a no-op, so the countdown only runs on a settled toolbar.
    if (IsCursorOverFloatingToolbar() || !FloatingToolbarPresenter::Instance().IsBound() ||
        IsHostWindowCloaked(::global_hwnd_ftb))
    {
        CancelFloatingToolbarAutoHideFade();
        g_ftb_auto_hide_deadline = now + FloatingToolbarAutoHideDelayMs();
        return;
    }
    if (!g_ftb_auto_hide_fading && now >= g_ftb_auto_hide_deadline)
    {
        FTB_DIAG_LOGF(L"ftb auto-hide fade started delay={}s", GetConfiguredFloatingToolbarAutoHideDelay());
        g_ftb_auto_hide_fading = true;
        g_ftb_auto_hide_fade_start = now;
        SetTimer(::global_hwnd_ftb, TIMER_ID_FTB_AUTO_HIDE_FADE, kFloatingToolbarAutoHideFadeStepMs, nullptr);
    }
}

void StepFloatingToolbarAutoHideFade()
{
    if (!g_ftb_auto_hide_fading)
    {
        KillTimer(::global_hwnd_ftb, TIMER_ID_FTB_AUTO_HIDE_FADE);
        return;
    }
    if (!IsWindowVisible(::global_hwnd_ftb))
    {
        // Hidden underneath the fade by someone else (fullscreen hook).
        CancelFloatingToolbarAutoHideFade();
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (IsCursorOverFloatingToolbar())
    {
        CancelFloatingToolbarAutoHideFade();
        g_ftb_auto_hide_deadline = now + FloatingToolbarAutoHideDelayMs();
        return;
    }
    const ULONGLONG elapsed = now - g_ftb_auto_hide_fade_start;
    if (elapsed < kFloatingToolbarAutoHideFadeMs)
    {
        const ULONGLONG remaining = kFloatingToolbarAutoHideFadeMs - elapsed;
        SetFloatingToolbarAlpha(static_cast<BYTE>(remaining * 255ULL / kFloatingToolbarAutoHideFadeMs));
        return;
    }
    FTB_DIAG_LOGF(L"ftb auto-hide fade finished");
    g_ftb_auto_hidden = true;
    // Hide at alpha 0 and leave it there: restoring 255 here (directly, or via
    // the cancel path in Disarm) paints one opaque frame before or during the
    // DWM hide transition. The next show restores the alpha instead.
    KillTimer(::global_hwnd_ftb, TIMER_ID_FTB_AUTO_HIDE_FADE);
    g_ftb_auto_hide_fading = false;
    SetFloatingToolbarAlpha(0);
    g_ftb_alpha_cleared = true;
    DisarmFloatingToolbarAutoHide();
    HideFloatingToolbarHost();
    if (IsWindowVisible(::global_hwnd_ftb) && !IsHostWindowCloaked(::global_hwnd_ftb))
    {
        // The hide did not take, so the host is still on screen.
        RestoreFloatingToolbarAlpha();
    }
}
} // namespace

void RestartFloatingToolbarAutoHide(const wchar_t *reason)
{
    if (!::global_hwnd_ftb)
    {
        return;
    }
    g_ftb_auto_hidden = false;
    DisarmFloatingToolbarAutoHide();
    ApplyConfiguredFloatingToolbarVisibility(reason);
}

void RevealAutoHiddenFloatingToolbar(const wchar_t *reason)
{
    if (!::global_hwnd_ftb || !GetConfiguredFloatingToolbarAutoHide())
    {
        return;
    }
    if (g_ftb_auto_hidden)
    {
        g_ftb_auto_hidden = false;
        ApplyConfiguredFloatingToolbarVisibility(reason);
    }
    if (IsWindowVisible(::global_hwnd_ftb))
    {
        ArmFloatingToolbarAutoHide();
    }
}

namespace
{
// Windows' own auxiliary input surfaces (the emoji panel, the touch keyboard) are
// hosted by the Windows text input host, and this product's own panels (tray menu,
// emoji / keyboard / handwriting) either belong to this process or live beside the
// Server in the same installation. The TIP treats focus moving to them as a
// temporary suspension and deliberately keeps the toolbar up (see
// floating_toolbar_visibility_policy.h and windows/src/Thread/ThreadFocusSink.cpp),
// so the foreground rule below must not read them as "another input method took
// over".
//
// The settings window is the exception: it is a configuration surface, not a text
// target, so there is no input state to show. Keeping the toolbar up there leaves
// the previous window's CN/EN, punctuation and width on screen with nothing to
// apply them to, which reads as a toolbar that stopped refreshing.
// macOS：按 bundle id 判断。系统的表情与符号面板、输入源切换器相当于 TextInputHost；本输入法自己的面板在本进程里；
// 设置 app 照参考实现除外；同一 bundle id 前缀（com.metasequoiaime.）的别的辅助进程算自己人。
bool IsAuxiliaryInputProcess(std::int32_t process_id, const std::string &bundle_id)
{
    if (process_id == 0)
    {
        return false;
    }
    if (process_id == getpid())
    {
        return true;
    }
    if (bundle_id == "com.apple.CharacterPaletteIM" || bundle_id == "com.apple.TextInputMenuAgent" ||
        bundle_id == "com.apple.TextInputSwitcher" || bundle_id == "com.apple.PressAndHold")
    {
        return true;
    }
    if (bundle_id == "com.metasequoiaime.MetasequoiaImeSettings")
    {
        return false;
    }
    return bundle_id.rfind("com.metasequoiaime.", 0) == 0;
}

// Windows' "Let me use a different input method for each app window" leaves this
// text service loaded in the window the user just left: focus moves to a thread
// that never had it, so no terminal deactivation is reported and the toolbar
// would keep hanging over an application that uses another input method. Decide
// from the foreground window's input thread instead of waiting for an edge this
// mode never sends.
//
// The active client cannot answer this. A route-only suspension clears it on
// every focus change inside a host (see event_listener_pipes.cpp), so it reads
// as "nothing is active" while the TIP is still loaded, connected and shown in
// the window the user is looking at. Connected ownership survives that.
bool ForegroundWindowUsesThisIme()
{
    // macOS：前台窗口 = 前台 app（NSWorkspace.frontmostApplication）。
    const std::int32_t foreground_process = WindowPlatform::FrontmostApplicationPid();
    if (foreground_process == 0)
    {
        // Nothing to attribute the toolbar to; the TIP lifecycle owns it.
        return true;
    }

    if (IsAuxiliaryInputProcess(foreground_process, WindowPlatform::FrontmostApplicationBundleId()))
    {
        return true;
    }

    return IsForegroundInputThreadConnectedPipeClient();
}
} // namespace

namespace
{
// Last foreground window this file has accounted for. The event hook and the
// poll fallback share it so a window change is settled exactly once.
// macOS：前台 app 的 pid 与它最前面的普通窗口号（WindowPlatform::FrontmostWindowToken）。
std::uint64_t g_last_foreground_window = 0;
} // namespace

void ScheduleFloatingToolbarForegroundReconcile()
{
    if (!::global_hwnd_ftb || !IsWindow(::global_hwnd_ftb))
    {
        return;
    }
    g_last_foreground_window = WindowPlatform::FrontmostWindowToken();
    // Only the newest foreground window matters: restarting the timer keeps a
    // single pending decision, so a burst of activations costs one apply.
    KillTimer(::global_hwnd_ftb, TIMER_ID_FTB_FOREGROUND_SETTLE);
    SetTimer(::global_hwnd_ftb, TIMER_ID_FTB_FOREGROUND_SETTLE, kFloatingToolbarForegroundSettleMs, nullptr);
}

void PollFloatingToolbarForegroundChange()
{
    if (!::global_hwnd_ftb || !IsWindow(::global_hwnd_ftb))
    {
        return;
    }
    // macOS：顺带跟 Caps Lock（参考实现由低级键盘钩子跟踪，这里没有授权时没有钩子）。
    PollServerCapsLockState();
    const std::uint64_t foreground = WindowPlatform::FrontmostWindowToken();
    if (foreground == g_last_foreground_window)
    {
        return;
    }
    ScheduleFloatingToolbarForegroundReconcile();
}

void ApplyConfiguredFloatingToolbarVisibility(const wchar_t *reason)
{
    if (!::global_hwnd_ftb)
    {
        FTB_DIAG_LOGF(L"apply reason={} skipped: toolbar window not created yet", reason);
        return;
    }
    // IPC ownership and this flag can only disagree in one direction. Terminal
    // deactivation clears the active client, so a live client alongside an
    // inactive flag is never legitimate: it means a WM_IMEACTIVATE edge was
    // lost, most often because the activation raced candidate-window creation.
    // Nothing else re-evaluates visibility afterwards, so the toolbar would stay
    // hidden until the user changed focus again.
    const uint64_t active_client = GetActivePipeClient().client_id;
    if (active_client != 0 && !g_is_ime_active)
    {
        FTB_DIAG_LOGF(L"reconcile reason={} active_client={} repairs ime_active false -> true", reason, active_client);
        g_is_ime_active = true;
    }

    // macOS：CheckFullscreen 自己看前台 app 最前面的普通窗口，参数被忽略。
    const bool fullscreen = CheckFullscreen(nullptr);
    const bool configured = GetConfiguredFloatingToolbarEnabled();
    // Switching the feature off must not leave the toolbar stuck hidden.
    if (!GetConfiguredFloatingToolbarAutoHide())
    {
        g_ftb_auto_hidden = false;
    }
    const bool foreground_uses_ime = ForegroundWindowUsesThisIme();
    const bool should_show = FanyImeUi::ShouldShowFloatingToolbar(configured, fullscreen, g_is_ime_active,
                                                                  g_ftb_auto_hidden, foreground_uses_ime);
    const bool is_visible = IsWindowVisible(::global_hwnd_ftb) != FALSE;
    const bool presenter_ready = FloatingToolbarPresenter::Instance().IsBound();

    // Each host-state snapshot crosses into DWM and walks the child windows, and
    // a burst of queued activations can drive hundreds of applies through here on
    // the UI thread. Collapsing identical consecutive records keeps the trace
    // complete without letting the diagnostics starve the UI thread.
    bool trace = false;
    if (::DiagnosticLog::IsEnabled())
    {
        // Every input of the decision, so a blank toolbar can be attributed to a
        // specific term rather than guessed at. Cloak and presenter readiness
        // matter more than IsWindowVisible once the host exists.
        std::wstring decision = fmt::format(
            L"apply reason={} active_client={} ime_active={} configured={} fullscreen={} "
            L"auto_hidden={} foreground_uses_ime={} "
            L"should_show={} was_visible={} was_cloaked={} presenter_ready={}",
            reason, active_client, g_is_ime_active, configured, fullscreen, g_ftb_auto_hidden, foreground_uses_ime,
            should_show, is_visible, IsHostWindowCloaked(::global_hwnd_ftb), presenter_ready);
        // The foreground window is not necessarily the process that hosts the TSF
        // client (UWP apps are framed by ApplicationFrameHost, and elevated
        // windows do not even deliver the foreground event to this process), so
        // name both threads. Without them a wrong hide/show cannot be attributed.
        // macOS：没有线程级的焦点信息，记前台 app 的 pid 与前端报告的前台客户端。
        decision += fmt::format(L" fg_pid={} fg_client={}", WindowPlatform::FrontmostApplicationPid(),
                                FanyImeInproc::ForegroundClient());

        // Applies are confined to the UI thread, so plain statics suffice.
        static std::wstring last_decision;
        static unsigned long long repeats = 0;
        trace = decision != last_decision;
        if (!trace)
        {
            ++repeats;
        }
        else
        {
            if (repeats != 0)
            {
                FTB_DIAG_LOGF(L"  (preceding apply record repeated {} more times)", repeats);
                repeats = 0;
            }
            last_decision = decision;
            ::DiagnosticLog::Write(decision);
            // The decision above only explains a hidden toolbar. A blank one
            // needs the host state, which nothing else reports.
            FTB_DIAG_LOGF(L"  state before reason={} {}", reason, DescribeFloatingToolbarHostState());
        }
    }
    // Whatever the decision was, record what it actually produced. A show that
    // leaves the state unchanged is the failure being hunted here.
    struct StateAfter
    {
        const wchar_t *reason;
        bool trace;
        ~StateAfter()
        {
            if (trace)
            {
                FTB_DIAG_LOGF(L"  state after  reason={} {}", reason, DescribeFloatingToolbarHostState());
            }
        }
    } state_after{reason, trace};

    if (should_show)
    {
        // Keep the dragged position across IME activate / config / fullscreen
        // exit. Only resize for the current DPI.
        LayoutFloatingToolbar(::global_hwnd_ftb);
        EnsureSmallWindowsTopmost(L"show-floating-toolbar");
        // Ensure may pin FTB last while the tray menu is open; put the menu
        // back on top without a visible flash. IsWindowVisible() cannot express
        // "open" here: the menu host spends all of startup visible-but-cloaked.
        if (IsTrayMenuOpenToUser())
        {
            RaiseTrayMenuAboveSmallWindows(L"after-show-floating-toolbar");
        }
        // Still hidden here, so putting the alpha back cannot flash.
        RestoreFloatingToolbarAlpha();
        if (!is_visible)
        {
            ShowWindow(::global_hwnd_ftb, SW_SHOWNA);
        }
        // Reveal only once there is something to reveal: without a presenter
        // uncloaking would just park an empty transparent rectangle on screen.
        if (presenter_ready)
        {
            SetHostWindowCloaked(::global_hwnd_ftb, false);
        }
        // A toolbar coming back from hidden counts down afresh; one that was
        // already up keeps its running countdown across repeated applies.
        if (!is_visible || !g_ftb_auto_hide_armed)
        {
            ArmFloatingToolbarAutoHide();
        }
    }
    else
    {
        DisarmFloatingToolbarAutoHide();
        if (is_visible)
        {
            HideFloatingToolbarHost();
        }
    }
}

// A toolbar whose presenter never came up has nothing to hide; keep it cloaked
// so it stays out of the way.
void HideFloatingToolbarHost()
{
    if (!::global_hwnd_ftb)
    {
        return;
    }
    // The fullscreen hook calls this directly, so without a line here the trace
    // shows a toolbar that became hidden with no apply to account for it.
    const bool presenter_ready = FloatingToolbarPresenter::Instance().IsBound();
    FTB_DIAG_LOGF(L"hide host presenter_ready={}", presenter_ready);
    if (!presenter_ready)
    {
        SetHostWindowCloaked(::global_hwnd_ftb, true);
        return;
    }
    ShowWindow(::global_hwnd_ftb, SW_HIDE);
}

void ApplyConfiguredFloatingToolbarSize()
{
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().ApplyAppearance();
        return;
    }
    ::FTB_WND_WIDTH = ConfiguredFloatingToolbarWidth();
    ::FTB_WND_HEIGHT = ConfiguredFloatingToolbarHeight();
    LayoutFloatingToolbar(::global_hwnd_ftb);
}

namespace
{
void RemeasureFloatingToolbarAfterDpiChange(HWND /*hwnd*/)
{
    if (FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().RelayoutHost();
    }
}
} // namespace

LRESULT CALLBACK WndProcFtbWindow(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    // The floating toolbar is persistent, so it cannot rely on being re-themed
    // on the next show (unlike the tray menu, which re-themes on every open).
    if (IsSystemLightDarkToggle(message, lParam) && FloatingToolbarPresenter::Instance().IsBound())
    {
        FloatingToolbarPresenter::Instance().ApplyTheme();
    }

    if (message == WM_NCHITTEST && FloatingToolbarPresenter::Instance().IsBound())
    {
        POINT client{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &client);
        if (FloatingToolbarPresenter::Instance().HitCaptionDrag(client))
        {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    if (FloatingToolbarPresenter::Instance().HandleMessage(message, wParam, lParam))
    {
        return message == WM_ERASEBKGND ? 1 : 0;
    }

    switch (message)
    {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case UPDATE_FTB_STATUS: {
        int capsLockState = (wParam >> 3) & 0x1;
        int cnEnState = (wParam >> 2) & 0x1;
        int doubleSingleByteState = (wParam >> 1) & 0x1;
        int puncState = wParam & 0x1;
        UpdateFtbCnEnAndDoubleSingleAndPuncState(cnEnState, doubleSingleByteState, puncState, capsLockState);
        break;
    }

    case UPDATE_FTB_ENGLISH_INPUT_MODE:
        UpdateFtbEnglishInputModeState(wParam != 0 ? 1 : 0);
        break;

    case UPDATE_FTB_INPUT_MODE:
        UpdateFtbInputModeState(wParam != 0 ? 1 : 0);
        break;

    case UPDATE_FTB_CAPS_LOCK:
        UpdateFtbCapsLockState(wParam != 0 ? 1 : 0);
        BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::CapsLockChanged,
                                               wParam != 0 ? L"1" : L"0");
        break;

    case WM_ENTERSIZEMOVE:
        KillTimer(hwnd, TIMER_ID_FTB_EXIT_SIZE_MOVE);
        g_ftb_user_drag = true;
        return 0;

    case WM_MOVE:
        if (IsWindowInMoveSizeLoop(hwnd))
            return 0;
        KillTimer(hwnd, TIMER_ID_FTB_EXIT_SIZE_MOVE);
        SetTimer(hwnd, TIMER_ID_FTB_EXIT_SIZE_MOVE, kFloatingToolbarExitSizeMoveSettleMs, nullptr);
        return DefWindowProc(hwnd, message, wParam, lParam);

    case WM_EXITSIZEMOVE:
        // 手动拖动只在松手后修正越界位置，先处理可能改变工具栏尺寸的跨屏重排。
        if (KillTimer(hwnd, TIMER_ID_FTB_DPI_REMEASURE))
        {
            RemeasureFloatingToolbarAfterDpiChange(hwnd);
        }
        KeepFloatingToolbarInsideVisibleScreens(hwnd);
        // macOS：WM_MOVE 的兜底定时器在程序移动窗口后也会发这条消息，只有真正拖过（WM_ENTERSIZEMOVE）才记位置。
        if (std::exchange(g_ftb_user_drag, false))
        {
            RememberFloatingToolbarPosition(hwnd);
        }
        return 0;

    // macOS：参考实现在 WM_WINDOWPOSCHANGED 里跟着拖动实时裁掉伸出屏幕的阴影（ClipFloatingToolbarToVisibleScreens）；
    // 那个裁剪在 macOS 上是空操作（NSWindow 伸出屏幕的部分本就不显示），宿主也不发这条消息。

    case WM_DPICHANGED: {
        const FLOAT scale = HIWORD(wParam) / 96.0f;
        // Apply Windows' recommended placement, also mid-drag: it keeps the
        // toolbar under the cursor so the DPI does not flip back and forth.
        const RECT *suggested = reinterpret_cast<const RECT *>(lParam);
        if (FloatingToolbarPresenter::Instance().IsBound())
        {
            FloatingToolbarPresenter::Instance().RelayoutHost(scale, suggested);
            ScheduleFloatingToolbarDpiRemeasure(hwnd);
            return 0;
        }
        // Size from DIPs * the DPI in wParam (GetWindowScale can lag).
        ::FTB_CONTENT_WIDTH_DIP = 0.0;
        ::FTB_CONTENT_HEIGHT_DIP = 0.0;
        LayoutFloatingToolbar(hwnd, scale > 0.0f ? scale : 0.0f, suggested);
        ScheduleFloatingToolbarDpiRemeasure(hwnd);
        return 0;
    }

    case WM_DISPLAYCHANGE: {
        // Resolution-only switches may not send WM_DPICHANGED. Reclamp + remasure.
        ScheduleFloatingToolbarDpiRemeasure(hwnd);
        return 0;
    }

    case WM_TIMER: {
        if (wParam == TIMER_ID_FTB_EXIT_SIZE_MOVE)
        {
            if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0)
            {
                KillTimer(hwnd, TIMER_ID_FTB_EXIT_SIZE_MOVE);
                SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
            }
            break;
        }
        if (wParam == TIMER_ID_FTB_FOREGROUND_POLL)
        {
            PollFloatingToolbarForegroundChange();
            break;
        }
        if (wParam == TIMER_ID_FTB_AUTO_HIDE)
        {
            PollFloatingToolbarAutoHide();
            break;
        }
        if (wParam == TIMER_ID_FTB_AUTO_HIDE_FADE)
        {
            StepFloatingToolbarAutoHideFade();
            break;
        }
        if (wParam == TIMER_ID_FTB_FOREGROUND_SETTLE)
        {
            KillTimer(hwnd, TIMER_ID_FTB_FOREGROUND_SETTLE);
            // The new foreground window and the activation it belongs to have had
            // their chance to arrive; whatever the state is now stands.
            ApplyConfiguredFloatingToolbarVisibility(L"foreground-settle");
            break;
        }
        if (wParam == TIMER_ID_FTB_DPI_REMEASURE)
        {
            KillTimer(hwnd, TIMER_ID_FTB_DPI_REMEASURE);
            RemeasureFloatingToolbarAfterDpiChange(hwnd);
            break;
        }
        break;
    }
    default: {
        return DefWindowProc(hwnd, message, wParam, lParam);
    }
    }
    return 0;
}
