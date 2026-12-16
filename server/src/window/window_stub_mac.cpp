// =====================================================================================================
// 临时实现（TEMPORARY）——window 负责人移植 server/src/window/ime_windows*.cpp 之后删除本文件。
// =====================================================================================================
//
// 实现 ipc 依赖的窗口接缝（window/window_bridge_mac.h）与 window/window_hook.h 里 ipc 用到的几个函数，
// 让输入链路在真正的候选窗 / 悬浮工具栏 / 托盘菜单移植完成之前就能端到端跑通：
//   * 候选窗：一个不抢焦点的 NSPanel，按 Global::LoadCandidatePageSnapshot() 画「序号. 候选」一行，
//     高亮当前项；画完把快照的代次回写给 Global::PublishRenderedCandidatePageGeneration，这样 worker
//     线程选词时等待的「已绘制回声」能及时到达（不回写的话每次数字/空格选词都要白等 80ms）。
//   * WM_HIDE_MAIN_WINDOW / WM_MOVE_CANDIDATE_WINDOW / WM_IMEACTIVATE / WM_IMEDEACTIVATE：隐藏 / 移动。
//   * WM_APPLY_IME_CONFIG / WM_APPLY_IME_INPUT_SCHEME：重读配置，把整套 worker 配置帧重新广播，
//     并让任务线程按新配置重建会话（参考实现 ime_windows_candidate.cpp 逐项比较后只广播变化项）。
//   * 悬浮工具栏、托盘菜单、光标状态提示：只接收消息、释放随消息转交的堆对象，不显示任何东西。
//   * Caps Lock 状态读 CGEventSourceFlagsState；RestartServerProcess 退出进程（IMK 进程由系统重新拉起）。
//
// NSPanel 的部分在 window_stub_panel_mac.mm（winshim 的 BOOL 与 Objective-C 的 BOOL 不能在同一个编译单元里）。

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>

#include <CoreGraphics/CoreGraphics.h>

#include "window/window_bridge_mac.h"
#include "window/window_stub_panel_mac.h"
#include "window/caret_state_indicator.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include "global/globals.h"
#include "config/ime_config.h"
#include "ipc/ipc.h"
#include "ipc/event_listener.h"
#include "ime_service.h"
#include "platform/mac/main_thread.h"

namespace
{
// 句柄只是本文件里几个静态对象的地址：ipc 只拿它们当不透明值比较和投递。
int g_candidate_token = 0;
int g_menu_token = 0;
int g_ftb_token = 0;
int g_caret_state_token = 0;

HWND TokenHandle(int &token)
{
    return reinterpret_cast<HWND>(&token);
}

std::atomic<bool> g_windows_alive{false};
std::atomic<int> g_synced_caps_lock{-1};
bool IsOurWindow(HWND hwnd)
{
    return hwnd != nullptr && (hwnd == TokenHandle(g_candidate_token) || hwnd == TokenHandle(g_menu_token) ||
                               hwnd == TokenHandle(g_ftb_token) || hwnd == TokenHandle(g_caret_state_token));
}

void ShowCandidateWindow()
{
    g_candidate_show_msg_pending.store(false);
    const Global::CandidatePageSnapshotPtr snapshot = Global::LoadCandidatePageSnapshot();
    if (!snapshot || snapshot->page_words.empty())
    {
        WindowStubPanel::Hide();
        ::is_global_wnd_cand_shown = false;
        Global::SetCandidateWindowRenderedVisible(false);
        return;
    }
    WindowStubPanel::Show(snapshot->page_words, snapshot->selected_index_in_page, Global::Point[0], Global::Point[1],
                          Global::INVALID_Y);
    ::is_global_wnd_cand_shown = true;
    Global::SetCandidateWindowRenderedVisible(true);
    Global::PublishRenderedCandidatePageGeneration(snapshot->generation);
}

void HideCandidateWindow()
{
    WindowStubPanel::Hide();
    ::is_global_wnd_cand_shown = false;
    Global::SetCandidateWindowRenderedVisible(false);
}

void ApplyConfig(bool input_scheme)
{
    if (ReloadImeConfigIfChanged() || input_scheme)
    {
        FanyNamedPipe::EnqueueApplyCandidatePageSizeTask();
        if (input_scheme)
            FanyNamedPipe::EnqueueReloadInputSessionTask();
        else
            FanyNamedPipe::EnqueueEnsureInputSessionMatchesConfigTask();
        FanyNamedPipe::BroadcastWorkerConfiguration();
        BroadcastConfiguredInputModeState();
        FanyNamedPipe::EnqueueRefreshCandidatePageTask();
    }
}

void Dispatch(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (!g_windows_alive.load())
    {
        // 窗口已销毁：只释放随消息转交的对象。
        if (message == WM_SHOW_CARET_STATE)
            delete reinterpret_cast<CaretStateIndicator::ShowRequest *>(lParam);
        else if (message == WM_MOVE_CARET_STATE)
            delete reinterpret_cast<POINT *>(lParam);
        else if (message == WM_LANGBAR_RIGHTCLICK)
            delete reinterpret_cast<RECT *>(lParam);
        return;
    }
    if (hwnd == TokenHandle(g_candidate_token))
    {
        if (message == WM_SHOW_MAIN_WINDOW)
            ShowCandidateWindow();
        else if (message == WM_HIDE_MAIN_WINDOW || message == WM_IMEDEACTIVATE)
            HideCandidateWindow();
        else if (message == WM_MOVE_CANDIDATE_WINDOW)
        {
            g_candidate_move_msg_pending.store(false);
            if (::is_global_wnd_cand_shown)
                WindowStubPanel::Move(Global::Point[0], Global::Point[1], Global::INVALID_Y);
        }
        else if (message == WM_APPLY_IME_CONFIG || message == WM_APPLY_IME_INPUT_SCHEME)
            ApplyConfig(message == WM_APPLY_IME_INPUT_SCHEME);
        else if (message == WM_CLS_DICT_CACHE)
            FanyNamedPipe::EnqueueResetInputSessionCacheTask();
        (void)wParam;
        return;
    }
    if (hwnd == TokenHandle(g_caret_state_token))
    {
        if (message == WM_SHOW_CARET_STATE)
            delete reinterpret_cast<CaretStateIndicator::ShowRequest *>(lParam);
        else if (message == WM_MOVE_CARET_STATE)
            delete reinterpret_cast<POINT *>(lParam);
        return;
    }
    if (hwnd == TokenHandle(g_menu_token))
    {
        if (message == WM_LANGBAR_RIGHTCLICK)
            delete reinterpret_cast<RECT *>(lParam);
        return;
    }
    // 悬浮工具栏的 UPDATE_FTB_* 状态消息：临时实现不显示工具栏。
}
} // namespace

BOOL ImeWindowPostMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (!IsOurWindow(hwnd) || message == 0)
        return FALSE;
    msime::mac::PostToMainThread([hwnd, message, wParam, lParam] { Dispatch(hwnd, message, wParam, lParam); });
    return TRUE;
}

BOOL ImeWindowIsWindow(HWND hwnd)
{
    return IsOurWindow(hwnd) && g_windows_alive.load() ? TRUE : FALSE;
}

bool CreateImeWindows()
{
    // 参考实现 RegisterCandidateWindowMessage 用 RegisterWindowMessage 取的三个运行时消息号。
    if (WM_SHOW_MAIN_WINDOW == 0)
    {
        WM_SHOW_MAIN_WINDOW = WM_USER + 0x300;
        WM_HIDE_MAIN_WINDOW = WM_USER + 0x301;
        WM_MOVE_CANDIDATE_WINDOW = WM_USER + 0x302;
    }
    ::global_hwnd = TokenHandle(g_candidate_token);
    ::global_hwnd_menu = TokenHandle(g_menu_token);
    ::global_hwnd_ftb = TokenHandle(g_ftb_token);
    ::global_hwnd_caret_state = TokenHandle(g_caret_state_token);
    g_windows_alive.store(true);
    // server-core 的进程内配置通知（WM_APPLY_IME_CONFIG / WM_APPLY_IME_INPUT_SCHEME / WM_CLS_DICT_CACHE……）
    // 改由这里接住，不再走 Aux。
    SetImeServerWindowMessageSink(
        [](UINT message, WPARAM wParam) { Dispatch(TokenHandle(g_candidate_token), message, wParam, 0); });
    return true;
}

void DestroyImeWindows()
{
    SetImeServerWindowMessageSink({});
    g_windows_alive.store(false);
    HideCandidateWindow();
    WindowStubPanel::Destroy();
    ::global_hwnd = nullptr;
    ::global_hwnd_menu = nullptr;
    ::global_hwnd_ftb = nullptr;
    ::global_hwnd_caret_state = nullptr;
}

// ---- window/window_hook.h（ipc 用到的部分）----

void InitServerCapsLockState()
{
    g_synced_caps_lock.store(-1);
}

int GetServerCapsLockState()
{
    // macOS 能直接读到系统的 Caps Lock 状态（参考实现靠低级键盘钩子跟踪，客户端再纠正漂移）。
    const CGEventFlags flags = CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState);
    return (flags & kCGEventFlagMaskAlphaShift) != 0 ? 1 : 0;
}

void SyncServerCapsLockState(bool enabled)
{
    g_synced_caps_lock.store(enabled ? 1 : 0);
}

void RestartServerProcess()
{
    // 参考实现以 Watchdog 的重启退出码退出，由 Watchdog 立刻拉起新进程。IMK 进程退出后，下一个需要
    // 输入法的客户端会让系统重新启动它。
    RequestImeServiceExit(0);
}
