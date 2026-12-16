#include "voice-input/voice_target.h"
#include "voice-input/voice_input_service.h"

#include <atomic>
#include <mutex>

// macOS replacement for the Windows WinEvent + UI Automation adapter. The reference captured
// the foreground HWND, the focused child HWND and its UIA runtime id; an input method process on
// macOS cannot (and needs no Accessibility permission to) inspect other processes' focus. The IMK
// frontend reports the active text client instead, and IMK only activates an input method for a
// text input client, so "a client is reported" is the editability verdict.
namespace VoiceInput
{
namespace
{
std::mutex g_focus_mutex;
std::uint64_t g_focused_client = 0;
std::int32_t g_focused_process = 0;
// Monotonic focus epoch; every reported change advances it (see voice_target.h).
std::atomic<std::uint64_t> g_focus_generation{1};
std::atomic<bool> g_tracking{false};
constexpr std::uint32_t kPlaceholderThread = 1;
} // namespace

bool InitializeTargetTracking()
{
    g_tracking.store(true, std::memory_order_relaxed);
    return true;
}

void ShutdownTargetTracking()
{
    g_tracking.store(false, std::memory_order_relaxed);
    g_focus_generation.fetch_add(1, std::memory_order_relaxed);
}

void SetFocusedClient(std::uint64_t client_id, std::int32_t process_id)
{
    std::lock_guard<std::mutex> lock(g_focus_mutex);
    if (client_id == g_focused_client && process_id == g_focused_process)
        return;
    g_focused_client = client_id;
    g_focused_process = client_id == 0 ? 0 : process_id;
    g_focus_generation.fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t FocusedClientId()
{
    std::lock_guard<std::mutex> lock(g_focus_mutex);
    return g_focused_client;
}

std::int32_t FocusedClientProcess()
{
    std::lock_guard<std::mutex> lock(g_focus_mutex);
    return g_focused_process;
}

Target CaptureTarget()
{
    Target target;
    std::lock_guard<std::mutex> lock(g_focus_mutex);
    target.generation = g_focus_generation.load(std::memory_order_relaxed);
    if (!g_tracking.load(std::memory_order_relaxed) || g_focused_client == 0)
        return target;
    const std::uintptr_t host =
        g_focused_process > 0 ? static_cast<std::uintptr_t>(g_focused_process) : static_cast<std::uintptr_t>(g_focused_client);
    target.foreground = host;
    target.focus = static_cast<std::uintptr_t>(g_focused_client);
    target.process = static_cast<std::uint32_t>(host);
    target.focus_process = static_cast<std::uint32_t>(host);
    target.thread = kPlaceholderThread;
    target.editable = true;
    return target;
}

bool IsTargetCurrentFast(const Target &target)
{
    if (!target.editable || !g_tracking.load(std::memory_order_relaxed))
        return false;
    std::lock_guard<std::mutex> lock(g_focus_mutex);
    return g_focus_generation.load(std::memory_order_relaxed) == target.generation && g_focused_client != 0 &&
           target.focus == static_cast<std::uintptr_t>(g_focused_client);
}
} // namespace VoiceInput
