// macOS：参考实现 server/src/ipc/ipc.cpp 的对应物。客户端登记、协商、激活纪元与焦点令牌的状态机
// 逐行保留；变化只在传输：原来写命名管道的 PipeEndpoint 换成向 FanyImeInproc 投递的进程内端点，
// 写失败（客户端 sink 已销毁）的处理路径与管道写失败完全相同。共享内存与事件对象不再存在。
#include "ipc.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iterator>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>
#include "engine/contracts/ipc_negotiation.h"
#include "ipc/active_client_state.h"
#include "ipc/event_listener.h"
#include "ipc/inproc_transport.h"
#include "ipc/outbound_session_state.h"
#include "ipc/pipe_write_policy.h"
#include "ipc/terminal_deactivation_policy.h"
#include "platform/mac/string_convert.h"
#include "config/ime_config.h"
#include "fmt/xchar.h"

// IPC logging is compiled out. The macros still have to *mention* their arguments, otherwise every
// parameter of the log helpers below is unreferenced (C4100). sizeof keeps the arguments in an
// unevaluated context, so nothing is computed and no side effect runs — only the name is used.
template <typename... Args> int FanyIpcDiscardLogArgs(const Args &...);
#define FANY_IPC_LOG_RAW(message) ((void)sizeof(FanyIpcDiscardLogArgs(message)))
#define FANY_IPC_LOGF(...) ((void)sizeof(FanyIpcDiscardLogArgs(__VA_ARGS__)))

namespace
{
// 参考实现的 PipeEndpoint：一个反向端点（ToTsf 或 ToTsfWorker）。Write 成功表示帧已排进该客户端的
// 主线程队列；客户端 sink 已经销毁（相当于管道对端关闭）时返回 false，调用方走原来的写失败路径。
class PipeEndpoint
{
  public:
    enum class Role
    {
        Reply,
        Worker,
    };

    PipeEndpoint(uint64_t client_id, Role role) : client_id_(client_id), role_(role)
    {
    }

    PipeEndpoint(const PipeEndpoint &) = delete;
    PipeEndpoint &operator=(const PipeEndpoint &) = delete;

    void Shutdown()
    {
        shutting_down_.store(true);
    }

    bool WriteReply(UINT msg_type, uint64_t request_id, const std::wstring &payload)
    {
        std::lock_guard lock(write_mutex_);
        if (shutting_down_.load() || role_ != Role::Reply)
        {
            return false;
        }
        return FanyImeInproc::DeliverReply(client_id_, msg_type, request_id, payload);
    }

    bool WriteWorker(UINT msg_type, const std::wstring &payload)
    {
        std::lock_guard lock(write_mutex_);
        if (shutting_down_.load() || role_ != Role::Worker)
        {
            return false;
        }
        return FanyImeInproc::DeliverWorker(client_id_, msg_type, payload);
    }

    bool WriteWorkerBatch(UINT msg_type, std::vector<std::wstring> payloads)
    {
        std::lock_guard lock(write_mutex_);
        if (shutting_down_.load() || role_ != Role::Worker)
        {
            return false;
        }
        return FanyImeInproc::DeliverWorkerBatch(client_id_, msg_type, std::move(payloads));
    }

  private:
    uint64_t client_id_ = 0;
    Role role_ = Role::Reply;
    std::mutex write_mutex_;
    std::atomic_bool shutting_down_ = false;
};

struct PipeClientSession
{
    FanyImeProtocol::Negotiation protocol;
    bool main_connected = false;
    uint64_t main_registration_id = 0;
    std::shared_ptr<PipeEndpoint> to_tsf_pipe;
    uint64_t to_tsf_registration_id = 0;
    bool to_tsf_ready = false;
    std::shared_ptr<PipeEndpoint> to_tsf_worker_thread_pipe;
    uint64_t to_tsf_worker_thread_registration_id = 0;
    bool to_tsf_worker_thread_ready = false;
    uint64_t focus_token = 0;
    uint64_t inactive_focus_token = 0;
    FanyImeIpc::OutboundSessionState outbound_state;
};

std::mutex g_pipe_clients_mutex;
std::condition_variable g_pipe_clients_cv;
std::unordered_map<uint64_t, PipeClientSession> g_pipe_clients;
FanyImeIpc::ActiveClientState g_active_client_state;
uint64_t g_next_pipe_registration_id = 0;

uint64_t NextPipeRegistrationIdLocked()
{
    ++g_next_pipe_registration_id;
    if (g_next_pipe_registration_id == 0)
    {
        ++g_next_pipe_registration_id;
    }
    return g_next_pipe_registration_id;
}

void LogPipeWriteFailure(const wchar_t *pipe_name, UINT msg_type)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] write failed on {}: msg_type={}", pipe_name, msg_type);
}

void LogPipeDisconnected(const wchar_t *pipe_name, UINT msg_type)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] Attempted to write to disconnected pipe {}: msg_type={}", pipe_name, msg_type);
}

void LogPipeWriteTarget(const wchar_t *pipe_name, uint64_t client_id, UINT msg_type, const std::wstring &payload)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] write target: pipe={}, client_id={}, msg_type={}, payload={}", pipe_name, client_id,
                  msg_type, payload);
}

void ShutdownEndpoints(std::vector<std::shared_ptr<PipeEndpoint>> endpoints)
{
    for (const auto &endpoint : endpoints)
    {
        if (endpoint)
        {
            endpoint->Shutdown();
        }
    }
}

// ProtocolReady/Mismatch 的前 6 个 UTF-16 码元，逐个放进 wchar_t（FanyImeInproc::ProtocolReplyFromPayload
// 的逆操作）。
std::wstring ProtocolReplyPayload(const FanyImeNamedpipeDataToTsf &reply)
{
    std::wstring payload;
    for (std::size_t i = 0; i < 6; ++i)
    {
        payload.push_back(static_cast<wchar_t>(reply.candidate_string[i]));
    }
    return payload;
}
} // namespace

int InitIpc()
{
    // 参考实现在这里建共享内存与命名事件；进程内都不需要。
    return 0;
}

int CloseIpc()
{
    return 0;
}

uint64_t RegisterMainPipeClient(uint64_t client_id)
{
    if (client_id == 0)
    {
        return 0;
    }

    uint64_t registration_id = 0;
    uint64_t invalidation_epoch = 0;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto &session = g_pipe_clients[client_id];
        if (g_active_client_state.is_current(client_id))
        {
            // A new main connection is a new logical session even when the
            // PID/TID-derived client id is unchanged. Advancing the epoch here
            // invalidates queued work and late replies from the old reader.
            session.inactive_focus_token = session.focus_token;
            invalidation_epoch = g_active_client_state.deactivate(client_id);
        }
        session.focus_token = 0;
        session.main_connected = true;
        session.main_registration_id = NextPipeRegistrationIdLocked();
        registration_id = session.main_registration_id;
    }

    FanyNamedPipe::EnqueuePipeSessionInvalidatedTask(client_id, invalidation_epoch);
    g_pipe_clients_cv.notify_all();
    return registration_id;
}

bool NegotiateMainPipeClient(const FanyImeNamedpipeData &hello, uint64_t registration_id)
{
    const auto protocol = FanyImeProtocol::Negotiate(
        hello, FanyImeProtocol::Capabilities | FanyImeProtocol::CharacterSetShortcut |
                   FanyImeProtocol::CompositionRestore | FanyImeProtocol::CaretStateIndicator |
                   FanyImeProtocol::LanguageSwitchRequest | FanyImeProtocol::InputStateShortcuts |
                   FanyImeProtocol::JapaneseCandidateKeys | FanyImeProtocol::JapaneseScriptKeys |
                   FanyImeProtocol::JapaneseUnitEditing | FanyImeProtocol::JapaneseKanaLayout |
                   FanyImeProtocol::JapaneseStandaloneMarks | FanyImeProtocol::JapaneseModeShortcut |
                   FanyImeProtocol::ReverseTemporaryInput | FanyImeProtocol::TemporaryJapaneseLongVowel |
                   FanyImeProtocol::VerbatimCandidate | FanyImeProtocol::VoiceInsertReceipt |
                   FanyImeProtocol::JapaneseBracketCandidates | FanyImeProtocol::LanguageSwitchTarget);
    std::lock_guard lock(g_pipe_clients_mutex);
    auto it = g_pipe_clients.find(hello.client_id);
    if (it == g_pipe_clients.end() || registration_id == 0 || it->second.main_registration_id != registration_id)
        return false;
    auto &session = it->second;
    session.protocol = protocol;
    if (protocol.legacy)
        return protocol.accepted;
    if (!session.to_tsf_pipe || !session.to_tsf_ready)
        return false;
    const auto reply = FanyImeProtocol::Reply(hello, protocol);
    // Tie the ACK to this main registration while the registry lock excludes
    // endpoint replacement. No activation or candidate result can precede it.
    return session.to_tsf_pipe->WriteReply(reply.msg_type, reply.request_id, ProtocolReplyPayload(reply)) &&
           protocol.accepted;
}

bool ClientNegotiatedCompositionRestore(uint64_t client_id)
{
    // A legacy (unversioned) client is reported with the server's own capability
    // set by FanyImeProtocol::Negotiate, so "legacy" has to exclude it here: an
    // old DLL treats an unknown reply type as a transport fault, not as a frame
    // to ignore. Only a versioned hello that advertised the bit may receive
    // CompositionRestored.
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::CompositionRestore) != 0;
}

bool ClientNegotiatedCaretStateIndicator(uint64_t client_id)
{
    // Legacy clients are excluded for the same reason as above: their key
    // packets carry the struct-default point, not a resolved caret anchor.
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::CaretStateIndicator) != 0;
}

bool ClientNegotiatedLanguageSwitchRequest(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::LanguageSwitchRequest) != 0;
}

bool ClientNegotiatedLanguageSwitchTarget(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::LanguageSwitchTarget) != 0;
}

bool ClientNegotiatedInputStateShortcuts(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::InputStateShortcuts) != 0;
}

bool ClientNegotiatedTemporaryJapanese(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::TemporaryJapaneseLongVowel) != 0;
}

bool ClientNegotiatedJapaneseCandidateKeys(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseCandidateKeys) != 0;
}

bool ClientNegotiatedJapaneseScriptKeys(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseScriptKeys) != 0;
}

bool ClientNegotiatedReverseTemporaryInput(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::ReverseTemporaryInput) != 0;
}

bool ClientNegotiatedJapaneseBracketCandidates(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseBracketCandidates) != 0;
}

bool ClientNegotiatedJapaneseKanaLayout(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseKanaLayout) != 0;
}

bool ClientNegotiatedJapaneseUnitEditing(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseUnitEditing) != 0;
}

bool ClientNegotiatedJapaneseModeShortcut(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::JapaneseModeShortcut) != 0;
}

bool ClientNegotiatedVerbatimCandidate(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::VerbatimCandidate) != 0;
}

bool ClientNegotiatedVoiceInsertReceipt(uint64_t client_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    return it != g_pipe_clients.end() && !it->second.protocol.legacy &&
           (it->second.protocol.capabilities & FanyImeProtocol::VoiceInsertReceipt) != 0;
}

uint64_t RegisterToTsfPipeClient(uint64_t client_id)
{
    if (client_id == 0)
    {
        return 0;
    }

    auto newEndpoint = std::make_shared<PipeEndpoint>(client_id, PipeEndpoint::Role::Reply);
    std::shared_ptr<PipeEndpoint> replacedEndpoint;
    std::shared_ptr<PipeEndpoint> failedEndpoint;
    uint64_t registration_id = 0;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto &session = g_pipe_clients[client_id];
        replacedEndpoint = std::move(session.to_tsf_pipe);
        const uint64_t replacedRegistrationId = session.to_tsf_registration_id;
        const bool replacedReady = session.to_tsf_ready;

        session.to_tsf_pipe = newEndpoint;
        session.to_tsf_registration_id = NextPipeRegistrationIdLocked();
        session.to_tsf_ready = false;

        // The ready ACK is written while the registry lock is held, so every
        // other reply sender is excluded and this is necessarily the first
        // frame on the newly published reverse endpoint.
        if (newEndpoint->WriteReply(Global::DataFromServerMsgType::PipeReady, 0, L""))
        {
            session.to_tsf_ready = true;
            session.outbound_state.mark_recovered(FanyImeIpc::OutboundRoute::Reply);
            registration_id = session.to_tsf_registration_id;
        }
        else
        {
            failedEndpoint = std::move(session.to_tsf_pipe);
            session.to_tsf_pipe = std::move(replacedEndpoint);
            session.to_tsf_registration_id = replacedRegistrationId;
            session.to_tsf_ready = replacedReady;
            if (!session.main_connected && !session.to_tsf_pipe && !session.to_tsf_worker_thread_pipe)
            {
                g_pipe_clients.erase(client_id);
            }
        }
    }

    if (failedEndpoint)
    {
        LogPipeWriteFailure(L"to-tsf-ready", Global::DataFromServerMsgType::PipeReady);
        return 0;
    }
    if (replacedEndpoint)
    {
        replacedEndpoint->Shutdown();
    }
    g_pipe_clients_cv.notify_all();
    return registration_id;
}

uint64_t RegisterToTsfWorkerThreadPipeClient(uint64_t client_id)
{
    if (client_id == 0)
    {
        return 0;
    }

    auto new_endpoint = std::make_shared<PipeEndpoint>(client_id, PipeEndpoint::Role::Worker);
    std::shared_ptr<PipeEndpoint> replaced_endpoint;
    std::shared_ptr<PipeEndpoint> failed_endpoint;
    uint64_t registration_id = 0;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto &session = g_pipe_clients[client_id];
        replaced_endpoint = std::move(session.to_tsf_worker_thread_pipe);
        const uint64_t replaced_registration_id = session.to_tsf_worker_thread_registration_id;
        const bool replaced_ready = session.to_tsf_worker_thread_ready;

        session.to_tsf_worker_thread_pipe = new_endpoint;
        session.to_tsf_worker_thread_registration_id = NextPipeRegistrationIdLocked();
        session.to_tsf_worker_thread_ready = false;

        // The ready ACK is written under the registry lock, so it is the first
        // frame and no status/focus/candidate writer can race ahead of it.
        if (new_endpoint->WriteWorker(Global::DataFromServerMsgTypeToTsfWorkerThread::PipeReady, L""))
        {
            session.to_tsf_worker_thread_ready = true;
            session.outbound_state.mark_recovered(FanyImeIpc::OutboundRoute::Worker);
            registration_id = session.to_tsf_worker_thread_registration_id;
        }
        else
        {
            failed_endpoint = std::move(session.to_tsf_worker_thread_pipe);
            session.to_tsf_worker_thread_pipe = std::move(replaced_endpoint);
            session.to_tsf_worker_thread_registration_id = replaced_registration_id;
            session.to_tsf_worker_thread_ready = replaced_ready;
            if (!session.main_connected && !session.to_tsf_pipe && !session.to_tsf_worker_thread_pipe)
            {
                g_pipe_clients.erase(client_id);
            }
        }
    }
    if (failed_endpoint)
    {
        LogPipeWriteFailure(L"to-tsf-worker-ready", Global::DataFromServerMsgTypeToTsfWorkerThread::PipeReady);
        return 0;
    }
    if (replaced_endpoint)
    {
        replaced_endpoint->Shutdown();
    }
    g_pipe_clients_cv.notify_all();
    return registration_id;
}

PipeClientUnregisterResult UnregisterPipeClientHandle(uint64_t client_id, UINT pipe_role, uint64_t registration_id)
{
    PipeClientUnregisterResult result;
    if (client_id == 0 || registration_id == 0)
    {
        return result;
    }

    std::vector<std::shared_ptr<PipeEndpoint>> endpoints_to_shutdown;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto it = g_pipe_clients.find(client_id);
        if (it == g_pipe_clients.end())
        {
            return result;
        }

        if (pipe_role == FanyImePipeRole::Main && it->second.main_connected &&
            it->second.main_registration_id == registration_id)
        {
            result.removed = true;
            it->second.main_connected = false;
            it->second.main_registration_id = 0;
            if (g_active_client_state.is_current(client_id))
            {
                it->second.inactive_focus_token = it->second.focus_token;
                result.deactivation_epoch = g_active_client_state.deactivate(client_id);
            }
            it->second.focus_token = 0;
        }
        else if (pipe_role == FanyImePipeRole::ToTsf && it->second.to_tsf_pipe &&
                 it->second.to_tsf_registration_id == registration_id)
        {
            result.removed = true;
            endpoints_to_shutdown.push_back(std::move(it->second.to_tsf_pipe));
            it->second.to_tsf_registration_id = 0;
            it->second.to_tsf_ready = false;
            it->second.outbound_state.mark_failed(FanyImeIpc::OutboundRoute::Reply);
            if (g_active_client_state.is_current(client_id))
            {
                it->second.inactive_focus_token = it->second.focus_token;
                result.deactivation_epoch = g_active_client_state.deactivate(client_id);
                it->second.focus_token = 0;
            }
        }
        else if (pipe_role == FanyImePipeRole::ToTsfWorkerThread && it->second.to_tsf_worker_thread_pipe &&
                 it->second.to_tsf_worker_thread_registration_id == registration_id)
        {
            result.removed = true;
            endpoints_to_shutdown.push_back(std::move(it->second.to_tsf_worker_thread_pipe));
            it->second.to_tsf_worker_thread_registration_id = 0;
            it->second.to_tsf_worker_thread_ready = false;
            it->second.outbound_state.mark_failed(FanyImeIpc::OutboundRoute::Worker);
            if (g_active_client_state.is_current(client_id))
            {
                it->second.inactive_focus_token = it->second.focus_token;
                result.deactivation_epoch = g_active_client_state.deactivate(client_id);
                it->second.focus_token = 0;
            }
        }

        if (!it->second.main_connected && !it->second.to_tsf_pipe && !it->second.to_tsf_worker_thread_pipe)
        {
            g_pipe_clients.erase(it);
        }
    }

    if (result.removed)
    {
        g_pipe_clients_cv.notify_all();
    }
    ShutdownEndpoints(std::move(endpoints_to_shutdown));
    return result;
}

bool IsPipeClientRegistrationCurrent(uint64_t client_id, UINT pipe_role, uint64_t registration_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    auto it = g_pipe_clients.find(client_id);
    if (client_id == 0 || registration_id == 0 || it == g_pipe_clients.end())
    {
        return false;
    }
    if (pipe_role == FanyImePipeRole::Main)
    {
        return it->second.main_registration_id == registration_id;
    }
    if (pipe_role == FanyImePipeRole::ToTsf)
    {
        return it->second.to_tsf_registration_id == registration_id;
    }
    if (pipe_role == FanyImePipeRole::ToTsfWorkerThread)
    {
        return it->second.to_tsf_worker_thread_registration_id == registration_id;
    }
    return false;
}

PipeClientActivation ActivatePipeClient(uint64_t client_id, uint64_t main_registration_id, bool wait_for_reverse_pipe,
                                        uint64_t focus_token, bool update_focus_token)
{
    std::unique_lock lock(g_pipe_clients_mutex);
    const auto routeReady = [&] {
        const auto it = g_pipe_clients.find(client_id);
        return client_id != 0 && main_registration_id != 0 && it != g_pipe_clients.end() &&
               it->second.main_connected && it->second.main_registration_id == main_registration_id &&
               it->second.to_tsf_pipe && it->second.to_tsf_registration_id != 0 && it->second.to_tsf_ready &&
               it->second.to_tsf_worker_thread_pipe && it->second.to_tsf_worker_thread_registration_id != 0 &&
               it->second.to_tsf_worker_thread_ready && !it->second.outbound_state.is_dirty();
    };

    if (wait_for_reverse_pipe && !routeReady())
    {
        g_pipe_clients_cv.wait_for(lock, std::chrono::milliseconds(100), routeReady);
    }
    if (!routeReady())
    {
        return {};
    }

    auto &session = g_pipe_clients.find(client_id)->second;
    if ((update_focus_token && focus_token == 0) || (!update_focus_token && session.focus_token == 0))
    {
        // Explicit activation must introduce a nonzero focus token, and an
        // implicit key fallback may only reuse a token from an already fenced
        // session. Never create an active epoch that cannot be acknowledged
        // on the worker pipe.
        return {};
    }
    const FanyImeIpc::ActiveClientTransition previous = g_active_client_state.snapshot();
    // Do not clear the displaced client's already-acknowledged focus token.
    // TextInputHost.exe temporarily becomes the active TSF client for Win+.,
    // but Windows does not reliably send the original application another
    // OnSetFocus/OnSetThreadFocus callback when the panel closes. Its first
    // real KeyEvent is therefore the only foreground signal available and
    // must be allowed to reuse that previously fenced token for implicit
    // activation. Explicit suspension/deactivation and pipe invalidation still
    // clear the owning session's token in their respective paths.
    const bool new_focus_session = update_focus_token && session.focus_token != focus_token;
    if (update_focus_token)
    {
        session.focus_token = focus_token;
    }
    const FanyImeIpc::ActiveClientTransition transition = new_focus_session && previous.client_id == client_id
                                                              ? g_active_client_state.renew(client_id)
                                                              : g_active_client_state.activate(client_id);
    if (transition.client_id != 0)
    {
        session.inactive_focus_token = 0;
    }
    return {transition.client_id, transition.epoch, transition.changed, session.focus_token};
}

uint64_t DeactivatePipeClient(uint64_t client_id, uint64_t main_registration_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    auto it = g_pipe_clients.find(client_id);
    if (client_id == 0 || main_registration_id == 0 || it == g_pipe_clients.end() ||
        it->second.main_registration_id != main_registration_id)
    {
        return 0;
    }
    const uint64_t epoch = g_active_client_state.deactivate(client_id);
    if (epoch != 0)
    {
        it->second.inactive_focus_token = it->second.focus_token;
        it->second.focus_token = 0;
    }
    return epoch;
}

uint64_t DeactivatePipeClientByFocusToken(uint64_t client_id, uint64_t focus_token)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    if (it == g_pipe_clients.end())
    {
        return 0;
    }

    const FanyImeIpc::ActiveClientTransition active = g_active_client_state.snapshot();
    const uint64_t inactive_epoch = g_active_client_state.terminal_deactivation_epoch(client_id);
    if (!FanyImeIpc::CanApplyTerminalDeactivationFallback(client_id, focus_token, active.client_id,
                                                          it->second.focus_token, inactive_epoch != 0,
                                                          it->second.inactive_focus_token))
    {
        return 0;
    }

    if (active.client_id == client_id)
    {
        const uint64_t epoch = g_active_client_state.deactivate(client_id);
        if (epoch != 0)
        {
            it->second.inactive_focus_token = it->second.focus_token;
            it->second.focus_token = 0;
        }
        return epoch;
    }
    return inactive_epoch;
}

uint64_t ResolvePipeClientTerminalDeactivationEpoch(uint64_t client_id, uint64_t transition_epoch)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    return g_active_client_state.terminal_deactivation_epoch(client_id, transition_epoch);
}

uint64_t RetirePipeRouteForInputMethodSwitch()
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(g_active_client_state.snapshot().client_id);
    if (it != g_pipe_clients.end())
    {
        it->second.inactive_focus_token = it->second.focus_token;
        it->second.focus_token = 0;
    }
    return g_active_client_state.retire_for_input_method_switch();
}

uint64_t DeactivatePipeRouteForForegroundClient(uint64_t client_id, uint64_t main_registration_id)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const auto it = g_pipe_clients.find(client_id);
    if (client_id == 0 || main_registration_id == 0 || it == g_pipe_clients.end() ||
        it->second.main_registration_id != main_registration_id)
    {
        return 0;
    }
    // The displaced owner keeps its acknowledged focus token, exactly as when
    // another activation displaces it: its next real key may implicitly
    // reactivate the route without a transport reset.
    const uint64_t epoch = g_active_client_state.retire_for_terminal_deactivation(client_id);
    if (epoch != 0 && it->second.focus_token != 0)
    {
        it->second.inactive_focus_token = it->second.focus_token;
        it->second.focus_token = 0;
    }
    return epoch;
}

PipeClientActivation GetActivePipeClient()
{
    std::lock_guard lock(g_pipe_clients_mutex);
    const FanyImeIpc::ActiveClientTransition snapshot = g_active_client_state.snapshot();
    uint64_t focus_token = 0;
    const auto session = g_pipe_clients.find(snapshot.client_id);
    if (session != g_pipe_clients.end())
    {
        focus_token = session->second.focus_token;
    }
    return {snapshot.client_id, snapshot.epoch, false, focus_token};
}

bool IsActivePipeClient(uint64_t client_id, uint64_t activation_epoch)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    return g_active_client_state.is_current(client_id, activation_epoch);
}

bool IsPipeActivationCurrent(uint64_t client_id, uint64_t activation_epoch)
{
    std::lock_guard lock(g_pipe_clients_mutex);
    return g_active_client_state.matches(client_id, activation_epoch);
}

bool IsForegroundInputThreadConnectedPipeClient()
{
    // 参考实现：前台窗口的输入线程是否属于某个仍连着的 TSF 客户端。macOS 上「前台输入」就是
    // 前端报告的那个拥有键盘焦点的 IMK 控制器（FanyImeInproc::SetForegroundClient）。
    const uint64_t foreground = FanyImeInproc::ForegroundClient();
    if (foreground == 0)
    {
        return false;
    }
    std::lock_guard lock(g_pipe_clients_mutex);
    return g_pipe_clients.find(foreground) != g_pipe_clients.end();
}

bool PipeClientOwnsForegroundInput(uint64_t client_id)
{
    return client_id != 0 && FanyImeInproc::ForegroundClient() == client_id;
}

void ShutdownPipeClients()
{
    std::vector<std::shared_ptr<PipeEndpoint>> endpoints_to_shutdown;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        for (auto &[client_id, session] : g_pipe_clients)
        {
            (void)client_id;
            if (session.to_tsf_pipe)
            {
                endpoints_to_shutdown.push_back(std::move(session.to_tsf_pipe));
            }
            if (session.to_tsf_worker_thread_pipe)
            {
                endpoints_to_shutdown.push_back(std::move(session.to_tsf_worker_thread_pipe));
            }
        }
        g_pipe_clients.clear();
        g_active_client_state.deactivate_current();
    }
    g_pipe_clients_cv.notify_all();

    ShutdownEndpoints(std::move(endpoints_to_shutdown));
}

int WriteDataToSharedMemory(              //
    const std::wstring &candidate_string, //
    bool write_flag                       //
)
{
    if (!write_flag)
    {
        return 0;
    }

    // The candidate window is in this process, so retain a local copy. The
    // cross-process mapping only existed for UI-less TSF hosts.
    Global::CandidateString = candidate_string;
    return 0;
}

int ReadDataFromSharedMemory(UINT read_flag)
{
    // 共享内存只为 UI-less 的 TSF 宿主读候选页而存在；进程内候选窗读 Global::CandidateString。
    (void)read_flag;
    return 0;
}

int ReadDataFromNamedPipe(UINT read_flag)
{
    if (read_flag >> 0 & 1u)
    {
        Global::Keycode = namedpipeData.keycode;
    }

    if (read_flag >> 1 & 1u)
    {
        Global::Wch = static_cast<WCHAR>(namedpipeData.wch);
    }

    if (read_flag >> 2 & 1u)
    {
        Global::ModifiersDown = namedpipeData.modifiers_down;
    }

    if (read_flag >> 3 & 1u)
    {
        Global::Point[0] = namedpipeData.point[0];
        Global::Point[1] = namedpipeData.point[1];
    }

    if (read_flag >> 4 & 1u)
    {
        Global::PinyinLength = namedpipeData.pinyin_length;
    }

    if (read_flag >> 5 & 1u)
    {
        // 线格式里的拼音串是 UTF-16 码元（FanyImeWireChar 在 macOS 上是 char16_t），std::wstring 装码点。
        const int length =
            std::clamp(namedpipeData.pinyin_length, 0, static_cast<int>(std::size(namedpipeData.pinyin_string)) - 1);
        Global::PinyinString =
            msime::text::Utf16ToWide(std::u16string_view(namedpipeData.pinyin_string, static_cast<size_t>(length)));
    }

    return 0;
}

bool SendToTsfClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type, uint64_t request_id,
                                 const std::wstring &pipeData)
{
    // 参考实现在这里检查 payload 是否超出线格式的 CandidateTextCapacity；进程内端点不受这个限制。
    LogPipeWriteTarget(L"to-tsf", client_id, msg_type, pipeData);

    std::shared_ptr<PipeEndpoint> endpoint;
    bool write_succeeded = false;
    bool failed_endpoint_removed = false;
    uint64_t invalidation_epoch = 0;
    {
        // Keep routing validation and the bounded NOWAIT write atomic with
        // respect to active-client and endpoint replacement.
        std::lock_guard lock(g_pipe_clients_mutex);
        auto it = g_pipe_clients.find(client_id);
        if (g_active_client_state.matches(client_id, activation_epoch) && it != g_pipe_clients.end() &&
            it->second.to_tsf_pipe && it->second.to_tsf_registration_id != 0 && it->second.to_tsf_ready)
        {
            endpoint = it->second.to_tsf_pipe;
            write_succeeded = endpoint->WriteReply(msg_type, request_id, pipeData);
            if (!write_succeeded)
            {
                // Remove the failed route and invalidate the exact epoch in
                // the same critical section as validation/write. A delayed
                // failure can therefore never deactivate a newer same-client
                // activation.
                it->second.to_tsf_pipe.reset();
                it->second.to_tsf_registration_id = 0;
                it->second.to_tsf_ready = false;
                it->second.outbound_state.mark_failed(FanyImeIpc::OutboundRoute::Reply);
                invalidation_epoch = g_active_client_state.invalidate(client_id, activation_epoch);
                if (invalidation_epoch != 0)
                {
                    it->second.inactive_focus_token = it->second.focus_token;
                    it->second.focus_token = 0;
                }
                failed_endpoint_removed = true;
            }
        }
    }

    if (!endpoint)
    {
        LogPipeDisconnected(L"to-tsf", msg_type);
        return false;
    }
    if (!write_succeeded)
    {
        LogPipeWriteFailure(L"to-tsf", msg_type);
        if (failed_endpoint_removed)
        {
            endpoint->Shutdown();
            g_pipe_clients_cv.notify_all();
            FanyNamedPipe::EnqueuePipeSessionInvalidatedTask(client_id, invalidation_epoch);
        }
        return false;
    }
    return true;
}

namespace
{
// 写失败时移除这个客户端的 worker 端点（与参考实现 SendWorkerPacket(s) 失败分支相同）。持锁调用。
uint64_t RemoveFailedWorkerEndpointLocked(uint64_t client_id, PipeClientSession &session)
{
    uint64_t invalidation_epoch = 0;
    const FanyImeIpc::ActiveClientTransition active = g_active_client_state.snapshot();
    session.to_tsf_worker_thread_pipe.reset();
    session.to_tsf_worker_thread_registration_id = 0;
    session.to_tsf_worker_thread_ready = false;
    session.outbound_state.mark_failed(FanyImeIpc::OutboundRoute::Worker);
    if (active.client_id == client_id)
    {
        invalidation_epoch = g_active_client_state.invalidate(client_id, active.epoch);
        if (invalidation_epoch != 0)
        {
            session.inactive_focus_token = session.focus_token;
            session.focus_token = 0;
        }
    }
    return invalidation_epoch;
}

bool SendWorkerPackets(uint64_t client_id, uint64_t activation_epoch, bool require_active, UINT msg_type,
                       std::vector<std::wstring> payloads)
{
    if (payloads.empty())
    {
        return true;
    }

    std::shared_ptr<PipeEndpoint> endpoint;
    bool write_succeeded = false;
    bool failed_endpoint_removed = false;
    uint64_t invalidation_epoch = 0;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto it = g_pipe_clients.find(client_id);
        const bool route_is_current = !require_active || g_active_client_state.matches(client_id, activation_epoch);
        if (client_id != 0 && route_is_current && it != g_pipe_clients.end() && it->second.to_tsf_worker_thread_pipe &&
            it->second.to_tsf_worker_thread_registration_id != 0 && it->second.to_tsf_worker_thread_ready)
        {
            endpoint = it->second.to_tsf_worker_thread_pipe;
            write_succeeded = endpoint->WriteWorkerBatch(msg_type, std::move(payloads));
            if (!write_succeeded)
            {
                invalidation_epoch = RemoveFailedWorkerEndpointLocked(client_id, it->second);
                failed_endpoint_removed = true;
            }
        }
    }

    if (!endpoint)
    {
        LogPipeDisconnected(L"to-tsf-worker", msg_type);
        return false;
    }
    if (!write_succeeded)
    {
        LogPipeWriteFailure(L"to-tsf-worker", msg_type);
        if (failed_endpoint_removed)
        {
            endpoint->Shutdown();
            g_pipe_clients_cv.notify_all();
            FanyNamedPipe::EnqueuePipeSessionInvalidatedTask(client_id, invalidation_epoch);
        }
        return false;
    }
    return true;
}

bool SendWorkerPacket(uint64_t client_id, uint64_t activation_epoch, bool require_active, UINT msg_type,
                      const std::wstring &pipe_data)
{
    if (msg_type == FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged &&
        !ClientNegotiatedTemporaryJapanese(client_id))
        return true;
    std::wstring policyPayload;
    if (msg_type == FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged && !pipe_data.empty())
    {
        auto policy = FanyImeTemporaryJapanese::FromPayload(pipe_data.front());
        if (!ClientNegotiatedJapaneseKanaLayout(client_id))
            policy &= FanyImeTemporaryJapanese::Allowed | FanyImeTemporaryJapanese::EnglishCandidates;
        if (!ClientNegotiatedJapaneseUnitEditing(client_id))
            policy &= ~FanyImeTemporaryJapanese::EditByKana;
        policyPayload.assign(1, FanyImeTemporaryJapanese::ToPayload(policy));
    }
    const std::wstring &payload = policyPayload.empty() ? pipe_data : policyPayload;
    LogPipeWriteTarget(L"to-tsf-worker", client_id, msg_type, payload);

    std::shared_ptr<PipeEndpoint> endpoint;
    bool write_succeeded = false;
    bool failed_endpoint_removed = false;
    uint64_t invalidation_epoch = 0;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        auto it = g_pipe_clients.find(client_id);
        const bool route_is_current = !require_active || g_active_client_state.matches(client_id, activation_epoch);
        if (client_id != 0 && route_is_current && it != g_pipe_clients.end() && it->second.to_tsf_worker_thread_pipe &&
            it->second.to_tsf_worker_thread_registration_id != 0 && it->second.to_tsf_worker_thread_ready)
        {
            endpoint = it->second.to_tsf_worker_thread_pipe;
            write_succeeded = endpoint->WriteWorker(msg_type, payload);
            if (!write_succeeded)
            {
                invalidation_epoch = RemoveFailedWorkerEndpointLocked(client_id, it->second);
                failed_endpoint_removed = true;
            }
        }
    }

    if (!endpoint)
    {
        LogPipeDisconnected(L"to-tsf-worker", msg_type);
        return false;
    }
    if (!write_succeeded)
    {
        LogPipeWriteFailure(L"to-tsf-worker", msg_type);
        if (failed_endpoint_removed)
        {
            endpoint->Shutdown();
            g_pipe_clients_cv.notify_all();
            FanyNamedPipe::EnqueuePipeSessionInvalidatedTask(client_id, invalidation_epoch);
        }
        return false;
    }
    return true;
}
} // namespace

bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, UINT msg_type, const std::wstring &pipeData)
{
    return SendWorkerPacket(client_id, 0, false, msg_type, pipeData);
}

bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                             const std::wstring &pipeData)
{
    return SendWorkerPacket(client_id, activation_epoch, true, msg_type, pipeData);
}

bool SendVoiceCompositionToTsfWorker(uint64_t client_id, uint64_t activation_epoch, UINT msg_type,
                                     const std::wstring &text)
{
    static std::atomic<unsigned int> generation{1};
    unsigned int next = generation.fetch_add(1, std::memory_order_relaxed);
    if (next == 0 || next > 0xFFFFu)
    {
        generation.store(1, std::memory_order_relaxed);
        next = 1;
    }
    const std::vector<std::wstring> payloads =
        FanyImeVoiceCompositionPipe::EncodeSnapshot(text, static_cast<wchar_t>(next));
    if (payloads.empty())
    {
        return false;
    }
    return SendWorkerPackets(client_id, activation_epoch, true, msg_type, payloads);
}

void SendToTsfViaNamedpipe(UINT msg_type, const std::wstring &pipeData)
{
    const PipeClientActivation active = GetActivePipeClient();
    if (active.client_id == 0)
    {
        LogPipeDisconnected(L"to-tsf", msg_type);
        return;
    }
    SendToTsfClientViaNamedpipe(active.client_id, active.epoch, msg_type, 0, pipeData);
}

void SendToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData)
{
    const PipeClientActivation active = GetActivePipeClient();
    if (active.client_id == 0)
    {
        LogPipeDisconnected(L"to-tsf-worker", msg_type);
        return;
    }
    SendWorkerPacket(active.client_id, active.epoch, true, msg_type, pipeData);
}

void BroadcastConfiguredInputModeState(uint64_t excluded_input_mode_client_id)
{
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::InputModeChanged,
                                           GetActiveInputMode() == "japanese" ? L"1" : L"0",
                                           excluded_input_mode_client_id);
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeChanged,
                                           FormatMidSentenceHelpcodeWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(
        Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeSemicolonChanged,
        FormatMidSentenceHelpcodeSemicolonWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeChanged,
                                           FormatDirectHelpcodeWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(
        Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeEndTriggerChanged,
        FormatDirectHelpcodeEndTriggerWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::PagingHelpcodeKeysChanged,
                                           FormatPagingHelpcodeWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(
        Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeUppercaseChanged,
        FormatMidSentenceHelpcodeUppercaseWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::EndHelpcodeTriggersChanged,
                                           FormatEndHelpcodeTriggersWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged,
                                           FanyNamedPipe::TemporaryJapanesePolicyPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::VModeChanged,
                                           FormatVModeWorkerPayload());
    // 生效的二三候选键随方案变（全拼的单引号、日语和注音为 0）。
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::CandidateSelectKeysChanged,
                                           FormatCandidateSelectKeysWorkerPayload());
    BroadcastToTsfWorkerThreadViaNamedpipe(Global::DataFromServerMsgTypeToTsfWorkerThread::PagingCommaPeriodChanged,
                                           FormatPagingCommaPeriodWorkerPayload());
}

void BroadcastToTsfWorkerThreadViaNamedpipe(UINT msg_type, const std::wstring &pipeData, uint64_t excluded_client_id)
{
    std::vector<uint64_t> client_ids;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        client_ids.reserve(g_pipe_clients.size());
        for (const auto &[client_id, session] : g_pipe_clients)
        {
            if (client_id != 0 && client_id != excluded_client_id && session.to_tsf_worker_thread_pipe &&
                session.to_tsf_worker_thread_registration_id != 0 && session.to_tsf_worker_thread_ready)
            {
                client_ids.push_back(client_id);
            }
        }
    }
    for (const uint64_t client_id : client_ids)
    {
        SendToTsfWorkerThreadClientViaNamedpipe(client_id, msg_type, pipeData);
    }
}

bool SendLanguageSwitchState(uint64_t client_id, uint64_t activation_epoch)
{
    // During an upgrade a host can keep an older DLL loaded. It ignores frames
    // above its MaxKnown, and a client that has not negotiated yet gets the
    // settings again on activation.
    const auto send = [&](std::uint32_t msg_type, const std::wstring &payload) {
        return activation_epoch != 0
                   ? SendToTsfWorkerThreadClientViaNamedpipe(client_id, activation_epoch, msg_type, payload)
                   : SendToTsfWorkerThreadClientViaNamedpipe(client_id, msg_type, payload);
    };
    bool sent = false;
    if (ClientNegotiatedLanguageSwitchRequest(client_id))
    {
        // The three-language cycle feature is gone; legacy clients stay on
        // their binary default-language/English toggle.
        sent |= send(Global::DataFromServerMsgTypeToTsfWorkerThread::LegacyLanguageCycleChanged, L"0");
    }
    if (ClientNegotiatedLanguageSwitchTarget(client_id))
    {
        sent |=
            send(Global::DataFromServerMsgTypeToTsfWorkerThread::LanguageSwitchTargetChanged,
                 std::wstring(1, FanyImeMultilingualInput::EncodeTargetPayload(GetConfiguredLanguageSwitchTarget())));
    }
    return sent;
}

void BroadcastLanguageSwitchState()
{
    std::vector<uint64_t> client_ids;
    {
        std::lock_guard lock(g_pipe_clients_mutex);
        client_ids.reserve(g_pipe_clients.size());
        for (const auto &[client_id, session] : g_pipe_clients)
        {
            if (client_id != 0 && session.to_tsf_worker_thread_pipe &&
                session.to_tsf_worker_thread_registration_id != 0 && session.to_tsf_worker_thread_ready)
            {
                client_ids.push_back(client_id);
            }
        }
    }
    for (const uint64_t client_id : client_ids)
    {
        SendLanguageSwitchState(client_id);
    }
}
