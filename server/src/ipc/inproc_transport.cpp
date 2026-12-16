// 进程内传输的实现：客户端登记表、server 线程（FIFO 帧队列）、向主线程投递回复与推送帧。
// 协议语义（握手、激活、路由）不在这里，见 event_listener_pipes.cpp 与 ipc.cpp。
#include "ipc/inproc_transport.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <utility>

#include "platform/mac/main_thread.h"

namespace FanyImeInproc
{
namespace
{
struct ClientEntry
{
    std::weak_ptr<ClientSink> sink;
};

std::mutex g_clients_mutex;
std::unordered_map<std::uint64_t, ClientEntry> g_clients;
std::uint64_t g_next_client_sequence = 0;
std::atomic<std::uint64_t> g_foreground_client{0};

std::mutex g_executor_mutex;
MainExecutor g_main_executor;

std::mutex g_sinks_mutex;
std::function<void(const std::wstring &)> g_diagnostic_sink;
std::function<void(const std::vector<std::uint8_t> &)> g_stats_sink;

// server 线程。参考实现每个 Main 管道连接一条读线程；进程内所有客户端共用一条串行线程，按投递顺序
// 处理，同一客户端的帧顺序与参考实现一致，不同客户端之间也不会交错出参考实现里不可能的顺序。
class ServerThread
{
  public:
    bool Start(MainFrameHandlers handlers)
    {
        std::lock_guard lock(mutex_);
        if (running_)
            return true;
        handlers_ = std::move(handlers);
        running_ = true;
        stopping_ = false;
        thread_ = std::thread([this] { Run(); });
        return true;
    }

    void Stop()
    {
        {
            std::lock_guard lock(mutex_);
            if (!running_)
                return;
            stopping_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable())
            thread_.join();
        std::lock_guard lock(mutex_);
        running_ = false;
        tasks_.clear();
        handlers_ = {};
    }

    bool Running()
    {
        std::lock_guard lock(mutex_);
        return running_ && !stopping_;
    }

    bool Post(std::function<void()> task)
    {
        {
            std::lock_guard lock(mutex_);
            if (!running_ || stopping_)
                return false;
            tasks_.push_back(std::move(task));
        }
        cv_.notify_one();
        return true;
    }

    MainFrameHandlers Handlers()
    {
        std::lock_guard lock(mutex_);
        return handlers_;
    }

    bool IsCurrent() const
    {
        return std::this_thread::get_id() == thread_id_.load();
    }

  private:
    void Run()
    {
        thread_id_.store(std::this_thread::get_id());
        for (;;)
        {
            std::function<void()> task;
            {
                std::unique_lock lock(mutex_);
                cv_.wait(lock, [this] { return stopping_ || !tasks_.empty(); });
                if (tasks_.empty())
                    break; // stopping and drained
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
            if (task)
                task();
        }
        thread_id_.store(std::thread::id{});
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> tasks_;
    std::thread thread_;
    std::atomic<std::thread::id> thread_id_{};
    MainFrameHandlers handlers_;
    bool running_ = false;
    bool stopping_ = false;
};

ServerThread &Server()
{
    static ServerThread *server = new ServerThread();
    return *server;
}

// server 线程上每个客户端的 Main 连接状态，对应 MainPipeClientThread 的局部变量
// （clientId / mainRegistrationId / helloReceived）。只在 server 线程上访问。
struct MainConnection
{
    bool hello_received = false;
    bool broken = false;
    std::uint64_t registration_id = 0;
};
std::unordered_map<std::uint64_t, MainConnection> g_main_connections;

std::shared_ptr<ClientSink> LockSink(std::uint64_t client_id)
{
    std::lock_guard lock(g_clients_mutex);
    const auto it = g_clients.find(client_id);
    if (it == g_clients.end())
        return nullptr;
    return it->second.sink.lock();
}

std::weak_ptr<ClientSink> WeakSink(std::uint64_t client_id, bool &known)
{
    std::lock_guard lock(g_clients_mutex);
    const auto it = g_clients.find(client_id);
    known = it != g_clients.end();
    return known ? it->second.sink : std::weak_ptr<ClientSink>{};
}

void ForgetClient(std::uint64_t client_id)
{
    std::lock_guard lock(g_clients_mutex);
    g_clients.erase(client_id);
}

// Main 连接断开（参考实现里 MainPipeClientThread 跳出循环之后的那段清理）。在 server 线程上调用。
void CloseMainConnection(std::uint64_t client_id, const MainFrameHandlers &handlers, bool notify_client)
{
    auto it = g_main_connections.find(client_id);
    const std::uint64_t registration = it != g_main_connections.end() ? it->second.registration_id : 0;
    if (it != g_main_connections.end())
        it->second.broken = true;
    if (handlers.disconnect)
        handlers.disconnect(client_id, registration);
    if (notify_client)
    {
        bool known = false;
        std::weak_ptr<ClientSink> weak = WeakSink(client_id, known);
        ForgetClient(client_id);
        if (known)
        {
            PostToClientThread([weak] {
                if (auto sink = weak.lock())
                    sink->OnDisconnected();
            });
        }
    }
}

bool IsSettlingEvent(const FanyImeNamedpipeData &frame)
{
    return (frame.event_type == FanyImePipeEventType::KeyEvent ||
            frame.event_type == FanyImePipeEventType::InputStateAction) &&
           frame.request_id != 0 && frame.request_id != FANY_IME_NO_REQUEST_ID;
}
} // namespace

FanyImeNamedpipeDataToTsf ProtocolReplyFromPayload(std::uint32_t msg_type, std::uint64_t request_id,
                                                  const std::wstring &payload)
{
    FanyImeNamedpipeDataToTsf reply{};
    reply.msg_type = msg_type;
    reply.request_id = request_id;
    for (std::size_t i = 0; i < payload.size() && i < 6; ++i)
        reply.candidate_string[i] = static_cast<FanyImeWireChar>(payload[i] & 0xFFFF);
    return reply;
}

void SetMainExecutor(MainExecutor executor)
{
    std::lock_guard lock(g_executor_mutex);
    g_main_executor = std::move(executor);
}

void PostToClientThread(std::function<void()> task)
{
    MainExecutor executor;
    {
        std::lock_guard lock(g_executor_mutex);
        executor = g_main_executor;
    }
    if (executor)
        executor(std::move(task));
    else
        msime::mac::PostToMainThread(std::move(task));
}

std::uint64_t Connect(std::weak_ptr<ClientSink> sink)
{
    if (!Server().Running())
        return 0;
    std::uint64_t client_id = 0;
    {
        std::lock_guard lock(g_clients_mutex);
        // 参考实现的 client_id 是 PID << 32 | TID。进程内沿用「高 32 位是进程号」，低 32 位是控制器序号。
        ++g_next_client_sequence;
        if ((g_next_client_sequence & 0xFFFFFFFFull) == 0)
            ++g_next_client_sequence;
        client_id = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(getpid())) << 32) |
                    (g_next_client_sequence & 0xFFFFFFFFull);
        g_clients[client_id] = ClientEntry{std::move(sink)};
    }
    const MainFrameHandlers handlers = Server().Handlers();
    if (handlers.connect && !handlers.connect(client_id))
    {
        ForgetClient(client_id);
        return 0;
    }
    return client_id;
}

void Disconnect(std::uint64_t client_id)
{
    if (client_id == 0)
        return;
    const bool posted = Server().Post([client_id] {
        const MainFrameHandlers handlers = Server().Handlers();
        auto it = g_main_connections.find(client_id);
        if (it == g_main_connections.end() || !it->second.broken)
            CloseMainConnection(client_id, handlers, false);
        g_main_connections.erase(client_id);
        ForgetClient(client_id);
    });
    if (!posted)
        ForgetClient(client_id);
}

bool PostMain(std::uint64_t client_id, const FanyImeNamedpipeData &frame)
{
    if (client_id == 0)
        return false;
    {
        std::lock_guard lock(g_clients_mutex);
        if (g_clients.find(client_id) == g_clients.end())
            return false;
    }
    FanyImeNamedpipeData packet = frame;
    packet.client_id = client_id;
    return Server().Post([client_id, packet] {
        const MainFrameHandlers handlers = Server().Handlers();
        MainConnection &connection = g_main_connections[client_id];
        if (connection.broken)
        {
            if (IsSettlingEvent(packet))
                DeliverRequestSettled(client_id, packet.request_id);
            return;
        }
        if (!connection.hello_received)
        {
            // 参考实现：第一帧必须是 ClientHello，否则断开这个 Main 连接。
            const std::uint64_t registration = handlers.hello ? handlers.hello(client_id, packet) : 0;
            if (registration == 0)
            {
                if (IsSettlingEvent(packet))
                    DeliverRequestSettled(client_id, packet.request_id);
                CloseMainConnection(client_id, handlers, true);
                return;
            }
            connection.hello_received = true;
            connection.registration_id = registration;
            return;
        }
        if (handlers.frame && !handlers.frame(client_id, connection.registration_id, packet))
        {
            if (IsSettlingEvent(packet))
                DeliverRequestSettled(client_id, packet.request_id);
            CloseMainConnection(client_id, handlers, true);
        }
    });
}

void SetForegroundClient(std::uint64_t client_id)
{
    g_foreground_client.store(client_id, std::memory_order_release);
}

std::uint64_t ForegroundClient()
{
    return g_foreground_client.load(std::memory_order_acquire);
}

void SubmitTsfDiagnosticLines(const std::wstring &lines)
{
    std::function<void(const std::wstring &)> sink;
    {
        std::lock_guard lock(g_sinks_mutex);
        sink = g_diagnostic_sink;
    }
    if (sink)
        sink(lines);
}

void SubmitStatsFrame(std::vector<std::uint8_t> frame)
{
    std::function<void(const std::vector<std::uint8_t> &)> sink;
    {
        std::lock_guard lock(g_sinks_mutex);
        sink = g_stats_sink;
    }
    if (sink)
        sink(frame);
}

void SetTsfDiagnosticSink(std::function<void(const std::wstring &)> sink)
{
    std::lock_guard lock(g_sinks_mutex);
    g_diagnostic_sink = std::move(sink);
}

void SetStatsFrameSink(std::function<void(const std::vector<std::uint8_t> &)> sink)
{
    std::lock_guard lock(g_sinks_mutex);
    g_stats_sink = std::move(sink);
}

bool StartServerThread(MainFrameHandlers handlers)
{
    return Server().Start(std::move(handlers));
}

void StopServerThread()
{
    // 先告诉每个还活着的客户端连接没了，再停线程：停线程之后投递的帧一律返回 false。
    std::vector<std::pair<std::uint64_t, std::weak_ptr<ClientSink>>> clients;
    {
        std::lock_guard lock(g_clients_mutex);
        for (const auto &[id, entry] : g_clients)
            clients.emplace_back(id, entry.sink);
        g_clients.clear();
    }
    Server().Stop();
    g_main_connections.clear();
    for (auto &[id, weak] : clients)
    {
        (void)id;
        PostToClientThread([weak] {
            if (auto sink = weak.lock())
                sink->OnDisconnected();
        });
    }
}

bool IsServerThreadRunning()
{
    return Server().Running();
}

void PostToServerThread(std::function<void()> task)
{
    Server().Post(std::move(task));
}

bool IsOnServerThread()
{
    return Server().IsCurrent();
}

bool IsClientAlive(std::uint64_t client_id)
{
    return LockSink(client_id) != nullptr;
}

bool DeliverReply(std::uint64_t client_id, std::uint32_t msg_type, std::uint64_t request_id, std::wstring payload)
{
    bool known = false;
    std::weak_ptr<ClientSink> weak = WeakSink(client_id, known);
    if (!known || weak.expired())
        return false;
    PostToClientThread([weak, msg_type, request_id, payload = std::move(payload)] {
        if (auto sink = weak.lock())
            sink->OnReply(msg_type, request_id, payload);
    });
    return true;
}

bool DeliverWorker(std::uint64_t client_id, std::uint32_t msg_type, std::wstring payload)
{
    bool known = false;
    std::weak_ptr<ClientSink> weak = WeakSink(client_id, known);
    if (!known || weak.expired())
        return false;
    PostToClientThread([weak, msg_type, payload = std::move(payload)] {
        if (auto sink = weak.lock())
            sink->OnWorker(msg_type, payload);
    });
    return true;
}

bool DeliverWorkerBatch(std::uint64_t client_id, std::uint32_t msg_type, std::vector<std::wstring> payloads)
{
    bool known = false;
    std::weak_ptr<ClientSink> weak = WeakSink(client_id, known);
    if (!known || weak.expired())
        return false;
    // 一个语音快照的各帧放在同一个主线程任务里连续交付，前端组装时不会被别的帧插进来（参考实现
    // 在同一把 worker 锁下连续写）。
    PostToClientThread([weak, msg_type, payloads = std::move(payloads)] {
        if (auto sink = weak.lock())
        {
            for (const std::wstring &payload : payloads)
                sink->OnWorker(msg_type, payload);
        }
    });
    return true;
}

void DeliverRequestSettled(std::uint64_t client_id, std::uint64_t request_id)
{
    bool known = false;
    std::weak_ptr<ClientSink> weak = WeakSink(client_id, known);
    if (!known)
        return;
    PostToClientThread([weak, request_id] {
        if (auto sink = weak.lock())
            sink->OnRequestSettled(request_id);
    });
}
} // namespace FanyImeInproc
