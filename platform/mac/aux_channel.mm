#include "aux_channel.h"

#include "main_thread.h"
#include "string_convert.h"

#import <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>

#include <cstdlib>
#include <memory>
#include <mutex>

namespace msime::mac
{
namespace
{
constexpr char kDefaultPortName[] = "com.metasequoiaime.inputmethod.MetasequoiaIME.aux";
// 与参考实现 Aux 管道 128 字节的读缓冲同量级；超长的消息直接拒收。
constexpr CFIndex kMaxMessageBytes = 16 * 1024;
constexpr SInt32 kMessageId = 1;

struct ListenerState
{
    std::mutex mutex;
    CFMessagePortRef port = nullptr;
    std::shared_ptr<AuxMessageHandler> handler;
};

ListenerState &State()
{
    static ListenerState *state = new ListenerState();
    return *state;
}

std::shared_ptr<AuxMessageHandler> CurrentHandler()
{
    ListenerState &state = State();
    std::lock_guard lock(state.mutex);
    return state.handler;
}

void Deliver(std::wstring message)
{
    // 回调在主线程上执行；取回调放在执行时，注销之后到达的消息直接丢掉。
    PostToMainThread([message = std::move(message)] {
        if (auto handler = CurrentHandler(); handler && *handler)
            (*handler)(message);
    });
}

CFDataRef PortCallback(CFMessagePortRef, SInt32 msgid, CFDataRef data, void *)
{
    if (msgid != kMessageId || data == nullptr)
        return nullptr;
    const CFIndex length = CFDataGetLength(data);
    if (length <= 0 || length > kMaxMessageBytes)
        return nullptr;
    const auto *bytes = reinterpret_cast<const char *>(CFDataGetBytePtr(data));
    Deliver(msime::text::Utf8ToWide(std::string_view(bytes, static_cast<size_t>(length))));
    return nullptr;
}

CFStringRef CreatePortName()
{
    const std::string name = AuxPortName();
    return CFStringCreateWithCString(kCFAllocatorDefault, name.c_str(), kCFStringEncodingUTF8);
}
} // namespace

std::string AuxPortName()
{
    if (const char *override_name = std::getenv("METASEQUOIA_IME_AUX_PORT_NAME");
        override_name != nullptr && override_name[0] != '\0')
        return override_name;
    return kDefaultPortName;
}

bool StartAuxListener(AuxMessageHandler handler)
{
    ListenerState &state = State();
    std::lock_guard lock(state.mutex);
    state.handler = std::make_shared<AuxMessageHandler>(std::move(handler));
    if (state.port != nullptr)
        return true;

    CFStringRef name = CreatePortName();
    CFMessagePortContext context{};
    Boolean should_free = false;
    CFMessagePortRef port = CFMessagePortCreateLocal(kCFAllocatorDefault, name, PortCallback, &context, &should_free);
    CFRelease(name);
    if (port == nullptr)
    {
        state.handler.reset();
        return false;
    }
    // 端口回调排进一个私有串行队列，在那里只做解码，然后转投主线程。不直接挂主队列：主线程
    // 忙的时候（候选窗绘制、按键处理）发送方也能立刻完成发送，不会白等到超时。
    static dispatch_queue_t queue = dispatch_queue_create("com.metasequoiaime.aux", DISPATCH_QUEUE_SERIAL);
    CFMessagePortSetDispatchQueue(port, queue);
    state.port = port;
    return true;
}

void StopAuxListener()
{
    ListenerState &state = State();
    std::lock_guard lock(state.mutex);
    if (state.port != nullptr)
    {
        CFMessagePortSetDispatchQueue(state.port, nullptr);
        CFMessagePortInvalidate(state.port);
        CFRelease(state.port);
        state.port = nullptr;
    }
    state.handler.reset();
}

bool IsAuxListenerRunning()
{
    ListenerState &state = State();
    std::lock_guard lock(state.mutex);
    return state.port != nullptr;
}

bool SendAuxMessageViaPort(const std::wstring &message, double timeout_seconds)
{
    const std::string utf8 = msime::text::WideToUtf8(message);
    if (utf8.empty() || static_cast<CFIndex>(utf8.size()) > kMaxMessageBytes)
        return false;
    CFStringRef name = CreatePortName();
    CFMessagePortRef remote = CFMessagePortCreateRemote(kCFAllocatorDefault, name);
    CFRelease(name);
    if (remote == nullptr)
        return false;
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(utf8.data()),
                                  static_cast<CFIndex>(utf8.size()));
    // 不要回复：replyMode 传 nullptr，只等对端收下。
    const SInt32 status = CFMessagePortSendRequest(remote, kMessageId, data, timeout_seconds, 0, nullptr, nullptr);
    CFRelease(data);
    CFMessagePortInvalidate(remote);
    CFRelease(remote);
    return status == kCFMessagePortSuccess;
}

bool SendAuxMessage(const std::wstring &message, double timeout_seconds)
{
    if (message.empty())
        return false;
    if (CurrentHandler() != nullptr && IsAuxListenerRunning())
    {
        Deliver(message);
        return true;
    }
    return SendAuxMessageViaPort(message, timeout_seconds);
}
} // namespace msime::mac
