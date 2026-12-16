// 光标位置兜底的查询线程，取位顺序参考 FullIME 的 caret_helper：系统光标 → MSAA OBJID_CARET → UIA。
// 不取屏幕中心之类的猜测位置：查不到就保持隐藏，和没有兜底时一样。
//
// macOS：没有系统光标 / MSAA / UIA。对应物是辅助功能 API：前台 app 获得焦点的文本元素的选区
// （kAXSelectedTextRangeAttribute）经 kAXBoundsForRangeParameterizedAttribute 换成屏幕矩形
// （WindowPlatform::QueryFocusedCaretRect，需要辅助功能授权，没有授权时返回 None）。结果记为 UiaCaretRange。
#include "window/caret_fallback.h"
#include "window/mac/window_platform_mac.h"

#include <condition_variable>
#include <mutex>
#include <thread>

#include <fmt/xchar.h>

#include "platform/mac/main_thread.h"

namespace CaretFallback
{
namespace
{
struct PendingRequest
{
    HWND notifyWindow = nullptr;
    UINT notifyMessage = 0;
    uint32_t generation = 0;
    DWORD clientProcessId = 0;
    ULONGLONG requestedTick = 0;
};

// 线程随进程常驻，状态有意不析构，免得进程退出时静态析构与查询线程互相等待
struct State
{
    std::mutex mutex;
    std::condition_variable wake;
    bool hasPending = false;
    PendingRequest pending;
    bool hasResult = false;
    Result result;
    bool started = false;
    // 前台 app 的 pid 只能在主线程上读（NSWorkspace），随请求一起带过来。
    std::int32_t foregroundPid = 0;
};

State &GetState()
{
    static State *state = new State();
    return *state;
}

Result Resolve(const PendingRequest &request, std::int32_t foregroundPid)
{
    Result result;
    result.generation = request.generation;
    // 参考实现只在前台窗口属于 clientProcessId 时查询。macOS 上 IMK 客户端就是前台 app，而进程内 client_id
    // 的高 32 位是输入法自己的 pid（ipc/inproc_transport.cpp），所以这里只要求有前台 app。
    if (foregroundPid <= 0)
    {
        result.trace = fmt::format(L"foreground_pid={} client_pid={}", foregroundPid, request.clientProcessId);
        return result;
    }
    RECT caret{};
    if (WindowPlatform::QueryFocusedCaretRect(foregroundPid, &caret, &result.trace))
    {
        // 与 DLL 送来的锚点一致：光标左下角
        result.source = Source::UiaCaretRange;
        result.anchor = POINT{caret.left, caret.bottom};
    }
    return result;
}

void WorkerLoop()
{
    State &state = GetState();
    for (;;)
    {
        PendingRequest request;
        std::int32_t foregroundPid = 0;
        {
            std::unique_lock<std::mutex> lock(state.mutex);
            state.wake.wait(lock, [&state] { return state.hasPending; });
            request = state.pending;
            foregroundPid = state.foregroundPid;
            state.hasPending = false;
        }
        Result result = Resolve(request, foregroundPid);
        result.elapsedMs = GetTickCount64() - request.requestedTick;
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.result = std::move(result);
            state.hasResult = true;
        }
        // PostMessageW 只能在主线程上碰宿主窗口表。
        const HWND notifyWindow = request.notifyWindow;
        const UINT notifyMessage = request.notifyMessage;
        const uint32_t generation = request.generation;
        msime::mac::PostToMainThread([notifyWindow, notifyMessage, generation] {
            if (IsWindow(notifyWindow))
            {
                SendMessageW(notifyWindow, notifyMessage, generation, 0);
            }
        });
    }
}
} // namespace

void Request(HWND notifyWindow, UINT notifyMessage, uint32_t generation, DWORD clientProcessId)
{
    State &state = GetState();
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.pending = {notifyWindow, notifyMessage, generation, clientProcessId, GetTickCount64()};
        state.foregroundPid = WindowPlatform::FrontmostApplicationPid();
        state.hasPending = true;
        if (!state.started)
        {
            state.started = true;
            std::thread(WorkerLoop).detach();
        }
    }
    state.wake.notify_one();
}

bool TakeResult(uint32_t generation, Result *result)
{
    State &state = GetState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.hasResult || state.result.generation != generation)
    {
        return false;
    }
    *result = std::move(state.result);
    state.hasResult = false;
    return true;
}

const wchar_t *SourceName(Source source)
{
    switch (source)
    {
    case Source::SystemCaret:
        return L"system-caret";
    case Source::MsaaCaret:
        return L"msaa-caret";
    case Source::UiaCaretRange:
        return L"uia-caret-range";
    case Source::UiaSelection:
        return L"uia-selection";
    default:
        return L"none";
    }
}
} // namespace CaretFallback
