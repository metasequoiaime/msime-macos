#include "utils/dr_dict_dock.h"

#include "utils/dr_dict_dock_policy.h"

#include <CoreFoundation/CoreFoundation.h>

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace DrDictDock
{
namespace
{
constexpr char kLookupPortName[] = "com.yldm.drdict.lookup";
std::mutex g_mutex;
std::condition_variable g_cv;
std::thread g_thread;
bool g_running = false;
State g_wanted;
State g_sent;
bool g_pending = false;

bool Send(const State &state)
{
    CFStringRef port_name = CFStringCreateWithCString(kCFAllocatorDefault, kLookupPortName, kCFStringEncodingUTF8);
    if (!port_name)
        return false;
    CFMessagePortRef remote = CFMessagePortCreateRemote(kCFAllocatorDefault, port_name);
    CFRelease(port_name);
    if (!remote)
        return false;
    const std::string payload = BuildPayload(state);
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(payload.data()),
                                  static_cast<CFIndex>(payload.size()));
    if (!data)
    {
        CFMessagePortInvalidate(remote);
        CFRelease(remote);
        return false;
    }
    const SInt32 status =
        CFMessagePortSendRequest(remote, static_cast<SInt32>(kDockRequest), data, 0.5, 0.5, nullptr, nullptr);
    CFRelease(data);
    CFMessagePortInvalidate(remote);
    CFRelease(remote);
    return status == kCFMessagePortSuccess;
}

void ThreadMain()
{
    std::unique_lock lock(g_mutex);
    while (true)
    {
        g_cv.wait(lock, [] { return !g_running || g_pending; });
        if (!g_running)
            break;
        g_pending = false;
        const State wanted = g_wanted;
        if (SameState(wanted, g_sent))
            continue;
        lock.unlock();
        const bool sent = Send(wanted);
        lock.lock();
        g_sent = sent ? wanted : State{};
    }
    if (g_sent.visible)
    {
        lock.unlock();
        Send(State{});
        lock.lock();
        g_sent = State{};
    }
}

void Want(State state)
{
    {
        std::lock_guard lock(g_mutex);
        if (!g_running)
            return;
        g_wanted = std::move(state);
        g_pending = true;
    }
    g_cv.notify_one();
}
} // namespace

void Start()
{
    std::lock_guard lock(g_mutex);
    if (g_running)
        return;
    g_running = true;
    try
    {
        g_thread = std::thread(ThreadMain);
    }
    catch (...)
    {
        g_running = false;
    }
}

void Stop()
{
    {
        std::lock_guard lock(g_mutex);
        if (!g_running)
            return;
        g_running = false;
    }
    g_cv.notify_all();
    if (g_thread.joinable())
        g_thread.join();
}

void Show(const std::wstring &word, const RECT &card)
{
    if (word.empty() || card.right <= card.left || card.bottom <= card.top)
    {
        Hide();
        return;
    }
    Want(State{true, word, DrDictLookup::CaretRect{card.left, card.top, card.right, card.bottom}});
}

void Hide()
{
    Want(State{});
}
} // namespace DrDictDock
