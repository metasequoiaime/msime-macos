#include "window_hook.h"
#include "config/ime_config.h"
#include "ime_windows.h"
#include "settings/settings_launcher.h"
#include "utils/window_utils.h"
#include "window/floating_toolbar_presenter.h"
#include "defines/globals.h"
#include "defines/defines.h"
#include "window/mac/window_platform_mac.h"
#include "ime_service.h"
#include "log/ftb_diag_log.h"
#include <atomic>
#include <fmt/xchar.h>
#include <spdlog/spdlog.h>
#include "platform/mac/main_thread.h"


namespace
{
std::atomic<int> g_caps_lock{0};
// Low-level hooks get every typematic repeat of a held key with no repeat
// flag, but Windows toggles Caps Lock only on the first press.
bool g_caps_key_held = false;

void PublishServerCapsLockState(int enabled)
{
    if (::global_hwnd_ftb && IsWindow(::global_hwnd_ftb))
    {
        PostMessage(::global_hwnd_ftb, UPDATE_FTB_CAPS_LOCK, static_cast<WPARAM>(enabled), 0);
    }
}
} // namespace

void InitServerCapsLockState()
{
    g_caps_lock.store(WindowPlatform::IsCapsLockOn() ? 1 : 0, std::memory_order_relaxed);
}

// macOS：参考实现靠低级键盘钩子跟踪 Caps Lock 的翻转；这里直接读系统状态，变了就照原样发给工具栏。
void PollServerCapsLockState()
{
    const int next = WindowPlatform::IsCapsLockOn() ? 1 : 0;
    if (g_caps_lock.exchange(next, std::memory_order_relaxed) != next)
    {
        PublishServerCapsLockState(next);
    }
}

int GetServerCapsLockState()
{
    return g_caps_lock.load(std::memory_order_relaxed);
}

void SyncServerCapsLockState(bool enabled)
{
    const int next = enabled ? 1 : 0;
    if (g_caps_lock.exchange(next, std::memory_order_relaxed) != next)
    {
        PublishServerCapsLockState(next);
    }
}

void RestartServerProcess()
{
    // 参考实现以 Watchdog 的重启退出码退出，由 Watchdog 立刻拉起新进程。IMK 进程退出后，下一个需要
    // 输入法的客户端会让系统重新启动它。
    UninstallServerKeyboardHook();
    RequestImeServiceExit(0);
}

namespace
{
// LowLevelKeyboardProc 的对应物：CGEventTap 的回调（主线程）。返回 true 表示吃掉这个键。
bool HandleGlobalKey(const WindowPlatform::GlobalKeyEvent &key)
{
    if (!key.keyDown)
    {
        if (key.vk == VK_CAPITAL)
        {
            g_caps_key_held = false;
        }
        return false;
    }

    // macOS：Caps Lock 的翻转由系统完成，这里只读结果（按下时状态已经变了）。
    if (key.vk == VK_CAPITAL && !g_caps_key_held)
    {
        g_caps_key_held = true;
        PollServerCapsLockState();
    }

    // Win 键 = Command。
    const bool ctrl = key.ctrl;
    const bool alt = key.alt;
    const bool shift = key.shift;
    const bool win = key.win;

    // Ctrl + Shift + Win + K opens the standalone screen keyboard. Consume the
    // shortcut so the foreground application does not receive a stray K.
    if (ctrl && shift && win && !alt && key.vk == 'K')
    {
        OpenKeyboardPanelApplication();
        return true;
    }

    //
    // Ctrl + Shift + Alt + T to terminate
    //
    if (ctrl && shift && alt && key.vk == 'T')
    {
        CloseSettingsApplication();
        CloseEmojiPanelApplication();
        CloseKeyboardPanelApplication();
        CloseHandwritingPanelApplication();
        RequestImeServiceExit(0);
    }

    //
    // Ctrl + Shift + Alt + R to restart
    //
    if (ctrl && shift && alt && key.vk == 'R')
    {
        RestartServerProcess();
    }

    //
    // Ctrl + Shift + Alt + C to clear ime engine cache
    //
    if (ctrl && shift && alt && key.vk == 'C')
    {
        PostMessage(::global_hwnd, WM_CLEAR_IME_ENGINE_CACHE, 0, 0);
    }

    //
    // Ctrl + Alt + Shift + 1-8 to delete candidate
    //
    if (!::is_global_wnd_cand_shown)
    {
        return false;
    }

    if (ctrl && alt && shift)
    {
        // 只处理主键盘数字
        int idx = -1;
        if (key.vk >= '1' && key.vk <= '8')
            idx = static_cast<int>(key.vk) - '1';

        if (idx >= 0)
        {
            // 执行候选项删除逻辑，PostMessage 给窗口过程去执行
            PostMessage(::global_hwnd, WM_DELETE_CANDIDATE, idx + 1, 0);
            // This is an IME command, not text intended for the foreground
            // application.  Consuming it also prevents an Alt+number side
            // effect in the application.
            return true;
        }
    }

    // 放行其他程序
    return false;
}
} // namespace

void InstallServerKeyboardHook()
{
    if (!WindowPlatform::StartGlobalKeyTap(HandleGlobalKey))
    {
        spdlog::info("server keyboard hook not installed (accessibility not granted); global shortcuts disabled");
    }
}

void UninstallServerKeyboardHook()
{
    WindowPlatform::StopGlobalKeyTap();
}

void InstallTrayMenuMouseHook()
{
    if (WindowPlatform::IsGlobalMouseDownMonitorActive())
    {
        return;
    }
    // LowLevelMouseProc：菜单外的左 / 右键按下就关菜单。
    WindowPlatform::StartGlobalMouseDownMonitor([](POINT pt) {
        RECT rc;
        GetWindowRect(global_hwnd_menu, &rc);
        if (!PtInRect(&rc, pt))
        {
            FTB_DIAG_LOGF(L"menu hide on click-outside {}", DescribeTrayMenuHostState());
            ShowWindow(global_hwnd_menu, SW_HIDE);
            UninstallTrayMenuMouseHook();
        }
    });
}

void UninstallTrayMenuMouseHook()
{
    // 回调执行中注销监视器是安全的：AppKit 在回调返回后才释放它。
    msime::mac::PostToMainThread([] { WindowPlatform::StopGlobalMouseDownMonitor(); });
}

static bool g_isHiddenDueToFullscreen = false;

void OnForegroundApplicationChanged()
{
    // Stay out of the way while the toolbar cannot paint: without a presenter
    // the host is only ever cloaked, so the check below would act on a toolbar
    // that is not on screen and leave g_isHiddenDueToFullscreen set for a
    // restore nobody asked for.
    if (!::global_hwnd_ftb || !FloatingToolbarPresenter::Instance().IsBound())
        return;

    // macOS：CheckFullscreen 判断的是前台 app 最前面的普通窗口（参数被忽略）。
    bool nowFullscreen = CheckFullscreen(nullptr);

    if (nowFullscreen)
    {
        if (IsWindowVisible(::global_hwnd_ftb))
        {
            // This hides the toolbar for as long as the foreground window keeps
            // looking fullscreen, so a false positive here is indistinguishable
            // from the toolbar failing to appear. Name the app that caused it.
            FTB_DIAG_LOGF(L"fullscreen detected: app={} -> hiding toolbar",
                          std::wstring(WindowPlatform::FrontmostApplicationBundleId().begin(),
                                       WindowPlatform::FrontmostApplicationBundleId().end()));
            HideFloatingToolbarHost();
            g_isHiddenDueToFullscreen = true;
        }
    }
    else
    {
        if (g_isHiddenDueToFullscreen)
        {
            ApplyConfiguredFloatingToolbarVisibility(L"fullscreen-exit");
            g_isHiddenDueToFullscreen = false;
        }
    }

    // Ownership belongs to the focused window, so only a real foreground change
    // can answer it.
    ScheduleFloatingToolbarForegroundReconcile();
}
