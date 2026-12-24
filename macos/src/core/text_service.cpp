// TextService：生命周期、传输与焦点会话、worker 推送帧。
// 对应参考实现 IME/MetasequoiaIME.cpp（ActivateEx / Deactivate / 本地重置）、IPC/Ipc.cpp 的客户端一侧
// （握手、焦点会话、回复缓存、各类 Main 帧）、IME/MetasequoiaIME_IpcWorker.cpp（worker 帧校验与分发）、
// IME/MetasequoiaIME_WindowProc.cpp 里的 WM_CheckGlobalCompartment / WM_ThreadFocus / WM_IpcReconnect。

#include "text_service.h"
#include "engine/contracts/voice_insert_receipt.h"

#include <algorithm>
#include <cwchar>

#include "stats_collector.h"
#include "tip_config.h"
#include "tip_globals.h"
#include "tip_log.h"
#include "engine/contracts/candidate_select_keys.h"
#include "engine/contracts/direct_helpcode.h"
#include "engine/contracts/enumeration_comma.h"
#include "engine/contracts/ipc_negotiation.h"
#include "engine/contracts/mid_sentence_helpcode.h"
#include "engine/contracts/paging_helpcode.h"
#include "engine/contracts/v_mode_input.h"
#include "engine/contracts/voice_composition_pipe.h"
#include "ipc/inproc_transport.h"
#include "platform/mac/main_thread.h"
#include "voice-input/voice_input_service.h"

// ---------------------------------------------------------------------------------------------------
// 传输接收端：转给 TextService（都在主线程上）。TextService 先于它销毁时 owner 被清空。
// ---------------------------------------------------------------------------------------------------
class TextService::Connection final : public FanyImeInproc::ClientSink
{
  public:
    explicit Connection(TextService *owner) : owner_(owner)
    {
    }
    void Detach()
    {
        owner_ = nullptr;
    }
    void OnReply(std::uint32_t msg_type, std::uint64_t request_id, const std::wstring &payload) override
    {
        if (owner_)
            owner_->_OnReply(msg_type, request_id, payload);
    }
    void OnWorker(std::uint32_t msg_type, const std::wstring &payload) override
    {
        if (owner_)
            owner_->_OnWorker(msg_type, payload);
    }
    void OnRequestSettled(std::uint64_t request_id) override
    {
        if (owner_)
            owner_->_OnRequestSettled(request_id);
    }
    void OnDisconnected() override
    {
        if (owner_)
            owner_->_OnDisconnected();
    }

  private:
    TextService *owner_;
};

bool ParseCreatingWordPayload(const std::wstring &data, CreatingWordPayload &payload)
{
    const size_t separator = data.find(L'\t');
    if (separator == std::wstring::npos)
    {
        return false;
    }
    payload.remaining_raw = data.substr(0, separator);
    const std::wstring rest = data.substr(separator + 1);
    const size_t second_separator = rest.find(L'\t');
    if (second_separator == std::wstring::npos)
    {
        payload.word = rest;
        return true;
    }
    payload.word = rest.substr(0, second_separator);
    const std::wstring tail = rest.substr(second_separator + 1);
    const size_t third_separator = tail.find(L'\t');
    if (third_separator == std::wstring::npos)
    {
        payload.display_preedit = tail;
        return true;
    }
    payload.display_preedit = tail.substr(0, third_separator);
    const std::wstring caret_text = tail.substr(third_separator + 1);
    if (caret_text.empty())
    {
        return true;
    }
    if (caret_text.size() > 9)
    {
        return false;
    }
    size_t caret = 0;
    for (const wchar_t ch : caret_text)
    {
        if (ch < L'0' || ch > L'9')
        {
            return false;
        }
        caret = caret * 10 + static_cast<size_t>(ch - L'0');
    }
    payload.has_caret = true;
    payload.caret = caret;
    return true;
}

namespace
{
constexpr size_t kMaxPendingReplyCount = 64;

void CopyWide(FanyImeWireChar *dest, size_t capacity, const std::wstring &text)
{
    const size_t n = (std::min)(text.size(), capacity - 1);
    for (size_t i = 0; i < n; ++i)
        dest[i] = static_cast<FanyImeWireChar>(text[i] & 0xFFFF);
    dest[n] = 0;
}

// 进程内的 worker payload 是 server 写进 FanyImeNamedpipeDataToTsfWorkerThread.data 的内容（不含结尾 NUL）。
// 校验函数按线格式（定长、NUL 结尾）写，这里还原一份。
std::vector<wchar_t> WorkerBuffer(const std::wstring &payload)
{
    std::vector<wchar_t> buffer(FanyImePipeLimits::CandidateTextCapacity, L'\0');
    const size_t n = (std::min)(payload.size(), buffer.size() - 1);
    std::copy(payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(n), buffer.begin());
    return buffer;
}

bool IsSingleFlag(const std::wstring &payload)
{
    return payload.size() == 1 && (payload[0] == L'0' || payload[0] == L'1');
}
} // namespace

// ---------------------------------------------------------------------------------------------------
// 构造 / 析构
// ---------------------------------------------------------------------------------------------------

TextService::TextService(TextClient *client) : _client(client), _engine(this)
{
    _connection = std::make_shared<Connection>(this);
    Global::CapsLockEnabled.store(KeyboardState::Current().Modifiers().capsLock, std::memory_order_relaxed);
    BindScope bind(this);
    _engine.InitializeCompartments();
}

TextService::~TextService()
{
    *_alive = false;
    if (_connection)
    {
        _connection->Detach();
    }
    _ClearDeferredKeyDowns();
    _ClearPendingKeyRequests();
    if (_clientId != 0)
    {
        if (FanyImeInproc::ForegroundClient() == _clientId)
        {
            FanyImeInproc::SetForegroundClient(0);
            VoiceInput::SetFocusedClient(0, 0);
        }
        FanyImeInproc::Disconnect(_clientId);
        _clientId = 0;
    }
}

void TextService::SetClient(TextClient *client)
{
    if (_client != client)
        _zhuyin.Finish(_client);
    _client = client;
}

bool TextService::IsImeOpen() const
{
    return _engine.GetIMEMode() != FALSE;
}

bool TextService::IsPunctuationChinese() const
{
    return _engine.GetPunctuationMode() != FALSE;
}

bool TextService::IsFullWidth() const
{
    return _engine.GetDoubleSingleByteMode() != FALSE;
}

bool TextService::IsJapaneseMode() const
{
    return Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
}

bool TextService::IsFocusSessionReady() const
{
    return _clientId != 0 && _bound.mainConnected && _IsExpectedWorkerFocusAcknowledged();
}

void TextService::_NotifyStatusObserver()
{
    if (_statusObserver)
    {
        _statusObserver();
    }
}

// ---------------------------------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------------------------------

void TextService::Activate()
{
    BindScope bind(this);
    TIP_LOG(L"activate client_id={} activated={}", _clientId, _activated);
    if (!_activated)
    {
        // ActivateEx：清掉上一轮的会话状态，按配置设置初始中英文。
        _activated = true;
        _focusResetPending = false;
        _activationRequired = false;
        _workerCommitReady = false;
        _acknowledgedWorkerFocusToken = 0;
        _localSessionResetPending = false;
        Global::CapsLockEnabled.store(KeyboardState::Current().Modifiers().capsLock, std::memory_order_relaxed);
        _engine.InitializeCompartments();
    }
    // OnSetFocus / WM_ThreadFocus：文档焦点回到本服务。
    _ClearSmartPunctuationAction();
    _backspaceHoldArmed = false;
    if (!_EnsureConnected())
    {
        return;
    }
    FanyImeInproc::SetForegroundClient(_clientId);
    VoiceInput::SetFocusedClient(_clientId, 0);
    _RequireFocusActivation();
    if (_EnsureFocusSessionActivated())
    {
        _SendCurrentImeStatusSnapshot();
        _ScheduleDeferredKeyDownDrain();
    }
    _NotifyStatusObserver();
}

void TextService::Deactivate()
{
    BindScope bind(this);
    _zhuyin.Finish(_client);
    TIP_LOG(L"deactivate client_id={} composing={}", _clientId, _composing);
    // 参考实现 OnKillThreadFocus：组合留在文档里（上屏；开了「离开时清除未选词的拼音」时拼音删掉，见
    // _EndCompositionOnBlur），候选会话结束；焦点会话挂起（ClientSuspended）。
    if (_composing || _candidatePresenter)
    {
        _EndCompositionOnBlur();
    }
    _ClearDeferredKeyDowns();
    _ClearPendingKeyRequests();
    _ClearPairedPunctuationStack();
    _ClearSmartPunctuationAction();
    _MarkFocusLost();
    if (_clientId != 0 && _bound.mainConnected)
    {
        _SendClientSuspended();
        _focusResetPending = false;
    }
    if (_clientId != 0 && FanyImeInproc::ForegroundClient() == _clientId)
    {
        FanyImeInproc::SetForegroundClient(0);
        VoiceInput::SetFocusedClient(0, 0);
    }
}

void TextService::TerminalDeactivate()
{
    BindScope bind(this);
    _zhuyin.Finish(_client);
    TIP_LOG(L"terminal deactivate client_id={}", _clientId);
    const std::uint64_t focusToken = _expectedWorkerFocusToken;
    if (_composing || _candidatePresenter)
    {
        _EndCompositionOnBlur();
    }
    _ClearDeferredKeyDowns();
    _ClearPendingKeyRequests();
    _MarkFocusLost();
    if (_clientId != 0 && _bound.mainConnected)
    {
        _SendClientDeactivated(focusToken);
        _focusResetPending = false;
    }
    if (_clientId != 0 && FanyImeInproc::ForegroundClient() == _clientId)
    {
        FanyImeInproc::SetForegroundClient(0);
        VoiceInput::SetFocusedClient(0, 0);
    }
    _activated = false;
}

void TextService::CommitComposition()
{
    BindScope bind(this);
    _zhuyin.Finish(_client);
    if (!_composing && !_candidatePresenter)
    {
        return;
    }
    TIP_LOG(L"commitComposition composing={} text_len={}", _composing, _compositionText.size());
    // 宿主要求结束组合（参考实现：OnCompositionTerminated —— 宿主结束组合，文本留在文档里）。
    _ClearDeferredKeyDowns();
    _ClearPendingKeyRequests();
    _EndCompositionOnBlur();
}

// ---------------------------------------------------------------------------------------------------
// 传输与焦点会话（Ipc.cpp）
// ---------------------------------------------------------------------------------------------------

std::uint64_t TextService::_NextRequestId()
{
    do
    {
        ++_nextRequestId;
    } while (_nextRequestId == FANY_IME_UNSOLICITED_REQUEST_ID || _nextRequestId == FANY_IME_NO_REQUEST_ID);
    return _nextRequestId;
}

bool TextService::_EnsureConnected()
{
    if (_clientId != 0)
    {
        return true;
    }
    _clientId = FanyImeInproc::Connect(_connection);
    if (_clientId == 0)
    {
        TIP_LOG(L"connect failed: server not running");
        return false;
    }
    _bound.mainConnected = false;
    _bound.negotiatedCapabilities = 0;
    _SendHello();
    return true;
}

void TextService::_SendHello()
{
    _helloRequestId = _NextRequestId();
    const FanyImeNamedpipeData hello =
        FanyImeProtocol::Hello(_clientId, _helloRequestId, FanyImeInproc::kInprocClientCapabilities);
    if (!FanyImeInproc::PostMain(_clientId, hello))
    {
        TIP_LOG(L"hello not delivered client_id={}", _clientId);
    }
}

void TextService::_CloseConnection()
{
    if (_clientId != 0)
    {
        if (FanyImeInproc::ForegroundClient() == _clientId)
        {
            FanyImeInproc::SetForegroundClient(0);
        }
        FanyImeInproc::Disconnect(_clientId);
    }
    _clientId = 0;
    _helloRequestId = 0;
    _bound.mainConnected = false;
    _bound.negotiatedCapabilities = 0;
    _bound.temporaryJapanesePolicy = 0;
    _workerCommitReady = false;
    _acknowledgedWorkerFocusToken = 0;
    _ResetReplyState();
}

bool TextService::_PostMainFrame(FanyImeNamedpipeData frame)
{
    if (_clientId == 0 || !_bound.mainConnected)
    {
        return false;
    }
    frame.client_id = _clientId;
    if (!FanyImeInproc::PostMain(_clientId, frame))
    {
        // DefinitelyNotSent：服务已停止或这个客户端已被注销。
        return false;
    }
    return true;
}

void TextService::_RequireFocusActivation()
{
    _activationRequired = true;
    _expectedWorkerFocusToken = _NextRequestId();
    _workerCommitReady = false;
    _acknowledgedWorkerFocusToken = 0;
}

void TextService::_MarkFocusLost()
{
    _focusResetPending = true;
    _activationRequired = false;
    _expectedWorkerFocusToken = 0;
    _workerCommitReady = false;
    _acknowledgedWorkerFocusToken = 0;
    _ResetReplyState();
    if (++_deferredKeyFocusGeneration == 0)
    {
        ++_deferredKeyFocusGeneration;
    }
}

bool TextService::_IsExpectedWorkerFocusAcknowledged() const
{
    return _expectedWorkerFocusToken != 0 && _workerCommitReady &&
           _acknowledgedWorkerFocusToken == _expectedWorkerFocusToken;
}

// 参考实现 EnsureNamedpipeFocusSessionActivated：先补发挂起（ClientSuspended），再发带令牌的
// ClientActivated；会话要等 worker 端回 FocusSessionReady(令牌) 才算建立。参考实现在这里最多阻塞
// 150ms 等回声；主线程不能等 server 线程，回声到达时（_OnWorker）再排空延迟队列。
bool TextService::_EnsureFocusSessionActivated()
{
    if (_localSessionResetPending || !_EnsureConnected() || !_bound.mainConnected)
    {
        return false;
    }
    if (_focusResetPending)
    {
        _SendClientSuspended();
        _focusResetPending = false;
    }
    if (!_activationRequired)
    {
        return _IsExpectedWorkerFocusAcknowledged();
    }
    if (FanyImeInproc::ForegroundClient() != _clientId)
    {
        // 只有拥有键盘焦点的那个客户端可以替换 server 的活动客户端（IsNamedpipeThreadFocused）。
        return false;
    }
    const std::uint64_t token = _expectedWorkerFocusToken;
    _SendClientActivated(token);
    if (_expectedWorkerFocusToken == token)
    {
        _activationRequired = false;
    }
    return _IsExpectedWorkerFocusAcknowledged();
}

void TextService::_MarkSessionDirty()
{
    // 参考实现 MarkNamedpipeSessionDirty：新令牌、重新激活，本地组合由重置取消。
    _RequireFocusActivation();
    _ResetReplyState();
    _RequestLocalSessionReset();
}

bool TextService::_SendKeyEvent(UINT code, WCHAR wch, UINT modifiersDown, const int *point, unsigned inputStateAction,
                                std::uint64_t *requestId)
{
    if (requestId)
    {
        *requestId = FANY_IME_NO_REQUEST_ID;
    }
    if (!_EnsureFocusSessionActivated() || _localSessionResetPending)
    {
        return false;
    }
    FanyImeNamedpipeData frame{};
    frame.event_type =
        inputStateAction ? FanyImePipeEventType::InputStateAction : FanyImePipeEventType::KeyEvent;
    frame.request_id = _NextRequestId();
    frame.keycode = inputStateAction ? inputStateAction : code;
    frame.wch = static_cast<FanyImeWireChar>(wch);
    frame.modifiers_down = modifiersDown;
    if (point)
    {
        frame.point[0] = point[0];
        frame.point[1] = point[1];
    }
    frame.pinyin_length = 0;
    frame.pinyin_string[0] = 0;
    if (!_PostMainFrame(frame))
    {
        return false;
    }
    if (requestId)
    {
        *requestId = frame.request_id;
    }
    return true;
}

void TextService::_SendShowCandidateWnd()
{
    FanyImeNamedpipeData frame{};
    frame.event_type = FanyImePipeEventType::ShowCandidateWnd;
    frame.request_id = 0;
    frame.point[0] = _caretPoint[0];
    frame.point[1] = _caretPoint[1];
    const std::wstring &buffer = _engine.GetKeystrokeBuffer();
    CopyWide(frame.pinyin_string, std::size(frame.pinyin_string), buffer);
    frame.pinyin_length = static_cast<int>((std::min)(buffer.size(), std::size(frame.pinyin_string) - 1));
    const bool sent = _PostMainFrame(frame);
    _hasSentCaretPoint = sent;
    _sentCaretPoint[0] = _caretPoint[0];
    _sentCaretPoint[1] = _caretPoint[1];
}

void TextService::_SendMoveCandidateWnd()
{
    FanyImeNamedpipeData frame{};
    frame.event_type = FanyImePipeEventType::MoveCandidateWnd;
    frame.point[0] = _caretPoint[0];
    frame.point[1] = _caretPoint[1];
    const bool sent = _PostMainFrame(frame);
    _hasSentCaretPoint = sent;
    _sentCaretPoint[0] = _caretPoint[0];
    _sentCaretPoint[1] = _caretPoint[1];
}

void TextService::_SendHideCandidateWnd()
{
    FanyImeNamedpipeData frame{};
    frame.event_type = FanyImePipeEventType::HideCandidateWnd;
    _PostMainFrame(frame);
}

void TextService::_SendHideCaretState()
{
    if (!SupportsCaretStateIndicator())
        return;
    FanyImeNamedpipeData frame{};
    frame.event_type = FanyImePipeEventType::HideCaretState;
    _PostMainFrame(frame);
}

void TextService::_SendClientActivated(std::uint64_t focusToken)
{
    if (focusToken == 0)
        return;
    FanyImeNamedpipeData frame{};
    frame.event_type = FanyImePipeEventType::ClientActivated;
    frame.request_id = focusToken;
    _PostMainFrame(frame);
}

void TextService::_SendClientSuspended()
{
    FanyImeNamedpipeData frame{};
    frame.event_type = FanyImePipeEventType::ClientSuspended;
    _PostMainFrame(frame);
}

void TextService::_SendClientDeactivated(std::uint64_t focusToken)
{
    FanyImeNamedpipeData frame{};
    frame.event_type = FanyImePipeEventType::ClientDeactivated;
    frame.request_id = focusToken;
    _PostMainFrame(frame);
}

// SendIMEStatusSnapshotToUIProcessViaNamedPipe：keycode=中文、modifiers_down=全角、pinyin_length=中文标点、
// wch=Caps Lock。
void TextService::_SendStatusSnapshot(bool assertsFocusOwnership)
{
    FanyImeNamedpipeData frame{};
    frame.event_type =
        assertsFocusOwnership ? FanyImePipeEventType::FocusRestored : FanyImePipeEventType::StatusSnapshot;
    frame.keycode = _engine.GetIMEMode() ? 1u : 0u;
    frame.modifiers_down = _engine.GetDoubleSingleByteMode() ? 1u : 0u;
    frame.pinyin_length = _engine.GetPunctuationMode() ? 1 : 0;
    frame.wch = KeyboardState::Current().Modifiers().capsLock ? 1 : 0;
    _PostMainFrame(frame);
}

void TextService::_SendCurrentImeStatusSnapshot(bool assertsFocusOwnership)
{
    if (!_activated)
    {
        return;
    }
    if (assertsFocusOwnership && FanyImeInproc::ForegroundClient() != _clientId)
    {
        return;
    }
    _SendStatusSnapshot(assertsFocusOwnership);
}

TextService::ServerReply TextService::_TryReadReply(std::uint64_t requestId)
{
    if (requestId == FANY_IME_NO_REQUEST_ID || requestId == FANY_IME_UNSOLICITED_REQUEST_ID)
    {
        return ServerReply{FanyImeReplyType::Normal, {}};
    }
    if (_clientId == 0)
    {
        return ServerReply{FanyImeReplyType::TransportUnavailable, {}};
    }
    const auto found = _pendingReplies.find(requestId);
    if (found == _pendingReplies.end())
    {
        // 参考实现的 50ms 软等待落空：Normal + 空串。进程内只在这个请求已经结算后才读，读不到就是
        // server 没有回复。
        return ServerReply{FanyImeReplyType::Normal, {}};
    }
    ServerReply reply = std::move(found->second);
    _pendingReplies.erase(found);
    return reply;
}

TextService::ServerReply TextService::_TryReadCommitReply(std::uint64_t requestId)
{
    if (requestId == FANY_IME_NO_REQUEST_ID || _clientId == 0)
    {
        return ServerReply{FanyImeReplyType::TransportUnavailable, {}};
    }
    const auto found = _pendingReplies.find(requestId);
    if (found == _pendingReplies.end())
    {
        // 参考实现：上屏窗口（1500ms）内没有回复 → TransportUnavailable，按「已送达、结果不明」处理。
        return ServerReply{FanyImeReplyType::TransportUnavailable, {}};
    }
    ServerReply reply = std::move(found->second);
    _pendingReplies.erase(found);
    return reply;
}

void TextService::_ResetReplyState()
{
    _pendingReplies.clear();
    _unsolicitedReplies.clear();
}

// ---------------------------------------------------------------------------------------------------
// 传输回调
// ---------------------------------------------------------------------------------------------------

void TextService::_OnReply(std::uint32_t msgType, std::uint64_t requestId, const std::wstring &payload)
{
    BindScope bind(this);
    if (FanyImeProtocol::IsNegotiationReply(msgType))
    {
        if (requestId != _helloRequestId || _helloRequestId == 0)
        {
            return;
        }
        const FanyImeNamedpipeDataToTsf reply = FanyImeInproc::ProtocolReplyFromPayload(msgType, requestId, payload);
        const bool accepted = FanyImeProtocol::AcceptReply(reply, requestId);
        _helloRequestId = 0;
        if (!accepted)
        {
            TIP_LOG(L"protocol mismatch client_id={}", _clientId);
            _CloseConnection();
            return;
        }
        _bound.mainConnected = true;
        _bound.negotiatedCapabilities = FanyImeProtocol::ReplyCapabilities(reply);
        TIP_LOG(L"protocol ready client_id={} caps={:#x}", _clientId, _bound.negotiatedCapabilities);
        // WM_IpcReconnect：握手完成后补上激活。
        if (_activated && _EnsureFocusSessionActivated())
        {
            _SendCurrentImeStatusSnapshot();
            _ScheduleDeferredKeyDownDrain();
        }
        return;
    }
    if (msgType == FanyImeReplyType::PipeReady)
    {
        return;
    }
    if (msgType > FanyImeReplyType::MaxKnown)
    {
        return;
    }
    if (requestId == FANY_IME_UNSOLICITED_REQUEST_ID)
    {
        _unsolicitedReplies.push_back(ServerReply{msgType, payload});
        while (_unsolicitedReplies.size() > kMaxPendingReplyCount)
        {
            _unsolicitedReplies.pop_front();
        }
        return;
    }
    _pendingReplies[requestId] = ServerReply{msgType, payload};
    auto oldest = _pendingReplies.begin();
    while (_pendingReplies.size() > kMaxPendingReplyCount)
    {
        if (oldest->first == requestId)
        {
            ++oldest;
        }
        oldest = _pendingReplies.erase(oldest);
    }
}

void TextService::_OnRequestSettled(std::uint64_t requestId)
{
    BindScope bind(this);
    const auto pending = _pendingKeyRequests.find(requestId);
    if (pending == _pendingKeyRequests.end())
    {
        // 没人等这个请求：它的回复（如果有）不会再被读，免得占着缓存。
        _pendingReplies.erase(requestId);
        return;
    }
    PendingKeyRequest request = std::move(pending->second);
    _pendingKeyRequests.erase(pending);
    _RunPendingKeyRequest(std::move(request));
}

void TextService::_OnDisconnected()
{
    BindScope bind(this);
    TIP_LOG(L"server disconnected client_id={}", _clientId);
    // WM_IpcWorkerDisconnected：server 一侧的组合没了，取消本地组合并吞掉排队的键。
    _bound.temporaryJapanesePolicy = 0;
    _workerCommitReady = false;
    _acknowledgedWorkerFocusToken = 0;
    _ResetVoiceCompositionAssemble();
    _ResetSessionAfterFailure(DeferredKeyFailureKind::Transport);
    _clientId = 0;
    _helloRequestId = 0;
    _bound.mainConnected = false;
    _bound.negotiatedCapabilities = 0;
    _ResetReplyState();
    _localSessionResetPending = false;
    if (_activated && FanyImeInproc::IsServerThreadRunning())
    {
        // 参考实现按 TIMER_CONNECT_ALL_NAMEDPIPE 重连；这里下一拍就重连（服务还在跑时）。
        std::weak_ptr<bool> alive = _alive;
        msime::mac::PostToMainThreadAfter(50, [this, alive]() {
            if (alive.expired() || !*alive.lock())
                return;
            if (_clientId == 0 && _activated)
                Activate();
        });
    }
}

// MetasequoiaIME_IpcWorker.cpp：逐帧校验，再按 opcode 分发。
void TextService::_OnWorker(std::uint32_t msgType, const std::wstring &payload)
{
    BindScope bind(this);
    if (msgType > FanyImeWorkerReplyType::MaxKnown)
    {
        return;
    }
    const std::vector<wchar_t> buf = WorkerBuffer(payload);
    bool validFrame = true;
    switch (msgType)
    {
    case FanyImeWorkerReplyType::PagingCommaPeriodChanged:
        if (payload.empty() || (payload[0] != L'0' && payload[0] != L'1'))
            validFrame = false;
        else if (payload.size() == 1)
            validFrame = true;
        else if (payload[1] == L'|')
            validFrame = GlobalSettings::isKnownTsfPreeditStyleWide(payload.c_str() + 2);
        else
            validFrame = false;
        break;
    case FanyImeWorkerReplyType::SmartPunctuationChanged:
    case FanyImeWorkerReplyType::SmartPunctuationRepeatToChineseChanged:
    case FanyImeWorkerReplyType::SmartPunctuationSpaceConvertChanged:
    case FanyImeWorkerReplyType::SmartPunctuationDirectDigitChanged:
    case FanyImeWorkerReplyType::SmartPunctuationDirectLetterChanged:
    case FanyImeWorkerReplyType::PairedPunctuationChanged:
    case FanyImeWorkerReplyType::MicrosoftShuangpinChanged:
    case FanyImeWorkerReplyType::MidSentenceHelpcodeChanged:
    case FanyImeWorkerReplyType::MidSentenceHelpcodeSemicolonChanged:
    case FanyImeWorkerReplyType::MidSentenceHelpcodeUppercaseChanged:
    case FanyImeWorkerReplyType::InputModeChanged:
    case FanyImeWorkerReplyType::LegacyLanguageCycleChanged:
    case FanyImeWorkerReplyType::CapsLockChanged:
    case FanyImeWorkerReplyType::TsfDiagnosticLogChanged:
    case FanyImeWorkerReplyType::StatisticsEnabledChanged:
    case FanyImeWorkerReplyType::AiContextUploadChanged:
    case FanyImeWorkerReplyType::HorizontalArrowSelectionChanged:
    case FanyImeWorkerReplyType::DiscardSpellingOnBlurChanged:
    case FanyImeWorkerReplyType::ChineseAsciiSpacingChanged:
        validFrame = IsSingleFlag(payload);
        break;
    case FanyImeWorkerReplyType::LanguageSwitchTargetChanged: {
        FanyImeMultilingualInput::Target target = FanyImeMultilingualInput::Target::Follow;
        validFrame = payload.size() == 1 && FanyImeMultilingualInput::DecodeTargetPayload(payload[0], target);
        break;
    }
    case FanyImeWorkerReplyType::FullwidthFollowsLanguageChanged:
        validFrame = payload.size() == 3 && std::all_of(payload.begin(), payload.end(),
                                                        [](wchar_t ch) { return ch == L'0' || ch == L'1'; });
        break;
    case FanyImeWorkerReplyType::CandidateSelectKeysChanged:
        validFrame = payload.size() == 1 && FanyImeCandidateSelectKeys::IsValidPayload(payload[0]);
        break;
    case FanyImeWorkerReplyType::PunctuationLockChanged:
    case FanyImeWorkerReplyType::VModeChanged:
        validFrame = payload.size() == 1 && (payload[0] == L'0' || payload[0] == L'1' || payload[0] == L'2');
        break;
    case FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged:
        validFrame = FanyImeTemporaryJapanese::IsValidPolicyFrame(buf.data(), buf.size());
        break;
    case FanyImeWorkerReplyType::PagingHelpcodeKeysChanged:
        validFrame = payload.size() == 1 && FanyImePagingHelpcode::IsValidPayload(payload[0]);
        break;
    case FanyImeWorkerReplyType::DirectHelpcodeChanged:
        validFrame = payload.size() == 1 && FanyImeDirectHelpcode::IsValidPayload(payload[0]);
        break;
    case FanyImeWorkerReplyType::EndHelpcodeTriggersChanged:
    case FanyImeWorkerReplyType::DirectHelpcodeEndTriggerChanged:
        validFrame = payload.size() == 1 && FanyImeEndHelpcode::IsValidPayload(payload[0]);
        break;
    case FanyImeWorkerReplyType::EnumerationCommaKeysChanged:
        validFrame = payload.size() == 1 && FanyImeEnumerationComma::IsValidPayload(payload[0]);
        break;
    case FanyImeWorkerReplyType::InsertVoiceText:
        validFrame = FanyImeVoiceInsert::Decode(payload).receipt != 0;
        break;
    case FanyImeWorkerReplyType::UpdateVoiceComposition:
    case FanyImeWorkerReplyType::CommitVoiceComposition:
        validFrame = FanyImeVoiceCompositionPipe::ParseFrame(buf.data(), buf.size()).valid;
        break;
    case FanyImeWorkerReplyType::PipeReady:
        validFrame = payload.empty();
        break;
    case FanyImeWorkerReplyType::FocusSessionReady:
        validFrame = !payload.empty() &&
                     std::all_of(payload.begin(), payload.end(), [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; });
        break;
    case FanyImeWorkerReplyType::UpdateInstallerReady:
        validFrame = !payload.empty() && std::count(payload.begin(), payload.end(), L'\t') == 2;
        break;
    default:
        break;
    }
    if (!validFrame)
    {
        if (msgType == FanyImeWorkerReplyType::UpdateVoiceComposition ||
            msgType == FanyImeWorkerReplyType::CommitVoiceComposition ||
            msgType == FanyImeWorkerReplyType::CancelVoiceComposition)
        {
            _ResetVoiceCompositionAssemble();
        }
        return;
    }

    const bool isVoiceSnapshot = msgType == FanyImeWorkerReplyType::UpdateVoiceComposition ||
                                 msgType == FanyImeWorkerReplyType::CommitVoiceComposition;
    if (!isVoiceSnapshot)
    {
        _ResetVoiceCompositionAssemble();
    }

    switch (msgType)
    {
    case FanyImeWorkerReplyType::FocusSessionReady: {
        const std::uint64_t focusToken = std::wcstoull(payload.c_str(), nullptr, 10);
        if (_expectedWorkerFocusToken != 0 && focusToken == _expectedWorkerFocusToken)
        {
            // server 对每个按键帧都会回声一次，只有第一次确认才算会话就绪。
            const bool newlyReady = !_workerCommitReady || _acknowledgedWorkerFocusToken != focusToken;
            _acknowledgedWorkerFocusToken = focusToken;
            _workerCommitReady = true;
            if (newlyReady)
            {
                TIP_LOG(L"focus session ready client_id={} token={}", _clientId, focusToken);
                // 激活时确认还没到，当时的状态快照没有发出；不补发的话工具栏会停在上一个客户端的状态。
                _SendCurrentImeStatusSnapshot();
            }
            _ScheduleDeferredKeyDownDrain();
        }
        break;
    }
    case FanyImeWorkerReplyType::CommitCurCandidate:
        if (_workerCommitReady)
            _DispatchUnsolicitedText(FUNCTION_FINALIZE_CANDIDATELIST, payload);
        break;
    case FanyImeWorkerReplyType::CommitCandidateAndContinue:
        if (_workerCommitReady && _IsFocusSessionCurrent(_expectedWorkerFocusToken))
            (void)_HandleCommitCandidateAndContinue(payload);
        break;
    case FanyImeWorkerReplyType::InsertText:
        if (_workerCommitReady)
            _DispatchUnsolicitedText(FUNCTION_INSERT_TEXT, payload);
        break;
    case FanyImeWorkerReplyType::InsertVoiceText:
        _HandleVoiceInsertText(payload);
        break;
    case FanyImeWorkerReplyType::UpdateVoiceComposition:
    case FanyImeWorkerReplyType::CommitVoiceComposition:
        _AssembleVoiceCompositionFrame(msgType, payload);
        break;
    case FanyImeWorkerReplyType::CancelVoiceComposition:
        if (_workerCommitReady)
            _DispatchUnsolicitedText(FUNCTION_CANCEL_VOICE_COMPOSITION, L"");
        break;
    case FanyImeWorkerReplyType::UpdateInstallerReady:
        // 参考实现弹 MessageBox 询问；macOS 版的更新提示由 IMK 层处理（没有界面时什么都不做）。
        TIP_LOG(L"update installer ready: {}", payload);
        break;
    case FanyImeWorkerReplyType::SwitchToEnglish:
    case FanyImeWorkerReplyType::SwitchToChinese:
    case FanyImeWorkerReplyType::SwitchToPuncEn:
    case FanyImeWorkerReplyType::SwitchToPuncCn:
    case FanyImeWorkerReplyType::SwitchToFullwidth:
    case FanyImeWorkerReplyType::SwitchToHalfwidth:
        if (_workerCommitReady && !_localSessionResetPending &&
            _acknowledgedWorkerFocusToken == _expectedWorkerFocusToken && _expectedWorkerFocusToken != 0)
        {
            _ApplyWorkerCompartmentSwitch(msgType);
        }
        break;
    case FanyImeWorkerReplyType::PagingCommaPeriodChanged:
        Global::PagingCommaPeriodEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        if (payload.size() > 1 && payload[1] == L'|')
            GlobalSettings::setTsfPreeditStyleFromWide(payload.c_str() + 2);
        break;
    case FanyImeWorkerReplyType::SmartPunctuationChanged:
        Global::SmartPunctuationEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::SmartPunctuationRepeatToChineseChanged:
        Global::SmartPunctuationRepeatToChineseEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::SmartPunctuationSpaceConvertChanged:
        Global::SmartPunctuationSpaceConvertEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::SmartPunctuationDirectDigitChanged:
        Global::SmartPunctuationDirectDigitEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::SmartPunctuationDirectLetterChanged:
        Global::SmartPunctuationDirectLetterEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::PairedPunctuationChanged:
        Global::PairedPunctuationEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::HorizontalArrowSelectionChanged:
        Global::HorizontalArrowSelectionEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::MicrosoftShuangpinChanged:
        Global::MicrosoftShuangpinEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::MidSentenceHelpcodeChanged:
        Global::MidSentenceHelpcodeEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::MidSentenceHelpcodeSemicolonChanged:
        Global::MidSentenceHelpcodeSemicolonEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::PagingHelpcodeKeysChanged:
        Global::PagingHelpcodeKeys.store(FanyImePagingHelpcode::GroupsFromPayload(payload[0]), std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::DirectHelpcodeChanged:
        Global::DirectHelpcodeSlashEnabled.store(FanyImeDirectHelpcode::SlashFromPayload(payload[0]),
                                                 std::memory_order_relaxed);
        Global::DirectHelpcodeEnabled.store(FanyImeDirectHelpcode::EnabledFromPayload(payload[0]),
                                            std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::DirectHelpcodeEndTriggerChanged:
        Global::DirectHelpcodeEndTriggerKeys.store(FanyImeEndHelpcode::FlagsFromPayload(payload[0]) &
                                                       (FanyImeEndHelpcode::kBacktick | FanyImeEndHelpcode::kSemicolon),
                                                   std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::MidSentenceHelpcodeUppercaseChanged:
        Global::MidSentenceHelpcodeUppercaseEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::EndHelpcodeTriggersChanged:
        Global::EndHelpcodeTriggers.store(FanyImeEndHelpcode::FlagsFromPayload(payload[0]), std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::EnumerationCommaKeysChanged:
        Global::EnumerationCommaKeys.store(FanyImeEnumerationComma::KeysFromPayload(payload[0]),
                                           std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::VModeChanged:
        Global::VModeTrigger.store(FanyImeVModeInput::TriggerFromPayload(payload[0]), std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::DiscardSpellingOnBlurChanged:
        Global::DiscardSpellingOnBlurEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::ChineseAsciiSpacingChanged:
        Global::ChineseAsciiSpacingEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::CandidateSelectKeysChanged:
        Global::CandidateSelectKeys.store(FanyImeCandidateSelectKeys::FlagsFromPayload(payload[0]),
                                          std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged:
        _bound.temporaryJapanesePolicy = FanyImeTemporaryJapanese::FromPayload(payload[0]);
        break;
    case FanyImeWorkerReplyType::InputModeChanged:
        Global::JapaneseInputModeEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        // 中文 ↔ 日语不改变开关状态，但对「全半角跟随语言」来说仍是换了语言。
        _engine.SyncCharacterWidthWithImeMode(_engine.GetIMEMode());
        _NotifyStatusObserver();
        break;
    case FanyImeWorkerReplyType::LanguageSwitchTargetChanged: {
        FanyImeMultilingualInput::Target target = FanyImeMultilingualInput::Target::Follow;
        if (FanyImeMultilingualInput::DecodeTargetPayload(payload[0], target))
            Global::LanguageSwitchTarget.store(target, std::memory_order_relaxed);
        break;
    }
    case FanyImeWorkerReplyType::FullwidthFollowsLanguageChanged:
        Global::FullwidthFollowsLanguageEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        Global::ChineseFullwidthEnabled.store(payload[1] == L'1', std::memory_order_relaxed);
        Global::JapaneseFullwidthEnabled.store(payload[2] == L'1', std::memory_order_relaxed);
        _engine.SyncCharacterWidthWithImeMode(_engine.GetIMEMode());
        break;
    case FanyImeWorkerReplyType::TsfDiagnosticLogChanged:
        Global::TsfDiagnosticLogEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::StatisticsEnabledChanged:
        Global::StatisticsEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::AiContextUploadChanged:
        Global::AiContextUploadEnabled.store(payload[0] == L'1', std::memory_order_relaxed);
        break;
    case FanyImeWorkerReplyType::PunctuationLockChanged: {
        int lock = Global::PunctuationLock::Follow;
        if (payload[0] == L'1')
            lock = Global::PunctuationLock::AlwaysChinese;
        else if (payload[0] == L'2')
            lock = Global::PunctuationLock::AlwaysEnglish;
        Global::PunctuationLockMode.store(lock, std::memory_order_relaxed);
        // WM_ApplyPunctuationLock：锁定值立刻生效。
        _engine.SetPunctuationMode(_engine.GetPunctuationMode());
        if (Global::IsPunctuationLocked())
        {
            _engine.SetPunctuationMode(Global::ResolvePunctuationOpen(_engine.GetPunctuationMode()));
        }
        _NotifyStatusObserver();
        break;
    }
    case FanyImeWorkerReplyType::CapsLockChanged: {
        const bool capsLockEnabled = payload[0] == L'1';
        Global::CapsLockEnabled.store(capsLockEnabled, std::memory_order_relaxed);
        // WM_SyncCapsLockPunctuation
        _engine.SyncPunctuationWithCapsLock(capsLockEnabled);
        _NotifyStatusObserver();
        break;
    }
    default:
        break;
    }
}

// WM_CheckGlobalCompartment
void TextService::_ApplyWorkerCompartmentSwitch(std::uint32_t messageType)
{
    if (messageType == FanyImeWorkerReplyType::SwitchToEnglish)
    {
        if (_composing || _candidatePresenter)
        {
            _KEYSTROKE_STATE keyState{};
            keyState.Category = CATEGORY_COMPOSING;
            keyState.Function = FUNCTION_TOGGLE_IME_MODE;
            if (FAILED(_InvokeKeyHandler(0, L'\0', keyState, FANY_IME_NO_REQUEST_ID)))
            {
                _ResetSessionAfterFailure(DeferredKeyFailureKind::Resync);
            }
        }
        _engine.SetIMEMode(FALSE);
    }
    else if (messageType == FanyImeWorkerReplyType::SwitchToChinese)
    {
        _engine.SetIMEMode(TRUE);
    }
    else if (messageType == FanyImeWorkerReplyType::SwitchToPuncEn)
    {
        _engine.SetPunctuationMode(FALSE);
    }
    else if (messageType == FanyImeWorkerReplyType::SwitchToPuncCn)
    {
        _engine.SetPunctuationMode(TRUE);
    }
    else if (messageType == FanyImeWorkerReplyType::SwitchToFullwidth)
    {
        _engine.SetDoubleSingleByteMode(TRUE);
    }
    else if (messageType == FanyImeWorkerReplyType::SwitchToHalfwidth)
    {
        _engine.SetDoubleSingleByteMode(FALSE);
    }
    _SendCurrentImeStatusSnapshot();
    _NotifyStatusObserver();
}

void TextService::_ResetVoiceCompositionAssemble()
{
    _voiceCompositionAssemble.clear();
    _voiceCompositionAssembleMsg = 0;
    _voiceCompositionAssembleGeneration = 0;
    _voiceCompositionAssembleActive = false;
}

void TextService::_AssembleVoiceCompositionFrame(std::uint32_t msgType, const std::wstring &payload)
{
    const std::vector<wchar_t> buf = WorkerBuffer(payload);
    const FanyImeVoiceCompositionPipe::Frame frame = FanyImeVoiceCompositionPipe::ParseFrame(buf.data(), buf.size());
    if (!frame.valid)
    {
        _ResetVoiceCompositionAssemble();
        return;
    }
    if (frame.first)
    {
        _voiceCompositionAssemble.clear();
        _voiceCompositionAssembleMsg = msgType;
        _voiceCompositionAssembleGeneration = frame.generation;
        _voiceCompositionAssembleActive = true;
    }
    else if (!_voiceCompositionAssembleActive || frame.generation != _voiceCompositionAssembleGeneration ||
             msgType != _voiceCompositionAssembleMsg)
    {
        _ResetVoiceCompositionAssemble();
        return;
    }
    if (_voiceCompositionAssemble.size() + frame.chunk.size() > FanyImeVoiceCompositionPipe::kMaxSnapshotChars)
    {
        _ResetVoiceCompositionAssemble();
        return;
    }
    _voiceCompositionAssemble.append(frame.chunk);
    if (!frame.last)
    {
        return;
    }
    const std::wstring snapshot = std::move(_voiceCompositionAssemble);
    _ResetVoiceCompositionAssemble();
    if (_workerCommitReady)
    {
        _DispatchUnsolicitedText(msgType == FanyImeWorkerReplyType::CommitVoiceComposition
                                     ? FUNCTION_COMMIT_VOICE_COMPOSITION
                                     : FUNCTION_UPDATE_VOICE_COMPOSITION,
                                 snapshot);
    }
}

// _PostServerTextDelivery + WM_CommitCandidate / WM_InsertText / 语音：参考实现先投递到 UI 线程再起
// edit session；这里已经在主线程上，直接执行（焦点会话与组合纪元的检查不变）。
void TextService::_DispatchUnsolicitedText(KEYSTROKE_FUNCTION function, const std::wstring &text)
{
    if (!_workerCommitReady || _localSessionResetPending || _acknowledgedWorkerFocusToken == 0 ||
        !_IsFocusSessionCurrent(_expectedWorkerFocusToken))
    {
        return;
    }
    _KEYSTROKE_STATE keyState{};
    keyState.Category = function == FUNCTION_FINALIZE_CANDIDATELIST ? CATEGORY_CANDIDATE : CATEGORY_COMPOSING;
    keyState.Function = function;
    (void)_InvokeKeyHandler(0, 0, keyState, FANY_IME_UNSOLICITED_REQUEST_ID, text);
}

void TextService::_HandleVoiceInsertText(const std::wstring &payload)
{
    const auto decoded = FanyImeVoiceInsert::Decode(payload);
    if (decoded.receipt == 0)
        return;
    bool accepted = false;
    if (_workerCommitReady && !_localSessionResetPending && _acknowledgedWorkerFocusToken != 0 &&
        _expectedWorkerFocusToken == decoded.focus && _IsFocusSessionCurrent(_expectedWorkerFocusToken))
    {
        _KEYSTROKE_STATE keyState{};
        keyState.Category = CATEGORY_COMPOSING;
        keyState.Function = FUNCTION_INSERT_TEXT;
        accepted = SUCCEEDED(_InvokeKeyHandler(0, 0, keyState, FANY_IME_UNSOLICITED_REQUEST_ID, std::wstring(decoded.text)));
    }
    FanyImeNamedpipeData frame{};
    frame.event_type = FanyImePipeEventType::VoiceInsertReceipt;
    frame.request_id = decoded.receipt;
    frame.keycode = accepted ? 1 : 0;
    frame.modifiers_down = 0;
    frame.pinyin_length = 0;
    frame.pinyin_string[0] = 0;
    _PostMainFrame(frame);
}

// ---------------------------------------------------------------------------------------------------
// 焦点令牌、本地重置（MetasequoiaIME.cpp）
// ---------------------------------------------------------------------------------------------------

std::uint64_t TextService::_CaptureFocusSessionToken() const
{
    return _expectedWorkerFocusToken;
}

bool TextService::_IsFocusSessionCurrent(std::uint64_t focusToken) const
{
    return focusToken != 0 && _clientId != 0 && _expectedWorkerFocusToken == focusToken &&
           _acknowledgedWorkerFocusToken == focusToken && _workerCommitReady && !_localSessionResetPending;
}

void TextService::_BumpCompositionEpoch()
{
    if (++_compositionEpoch == 0)
    {
        ++_compositionEpoch;
    }
}

// 参考实现 _RequestLocalSessionReset：在 edit session 里取消组合（FUNCTION_CANCEL），完成后重开传输。
// 主线程上随时可以改宿主文档，所以同步完成。
void TextService::_RequestLocalSessionReset()
{
    _localSessionResetPending = true;
    _ClearPendingKeyRequests();
    _LocalReset();
    _localSessionResetPending = false;
    _ReleaseIdleDeferredProjection();
    if (_activated && _EnsureFocusSessionActivated())
    {
        _SendCurrentImeStatusSnapshot();
        _ScheduleDeferredKeyDownDrain();
    }
}

void TextService::_LocalReset()
{
    if (_composing || _candidatePresenter)
    {
        _KEYSTROKE_STATE keyState{};
        keyState.Category = CATEGORY_COMPOSING;
        keyState.Function = FUNCTION_CANCEL;
        (void)_KeyStateHandler(keyState.Category, keyState.Function, 0, L'\0', FANY_IME_NO_REQUEST_ID, {});
    }
}

// _RequestLocalResync：焦点令牌不变，只取消本地组合，然后让 server 也清掉它那份（HideCandidateWnd）。
bool TextService::_RequestLocalResync()
{
    _localSessionResetPending = true;
    _ClearPendingKeyRequests();
    _LocalReset();
    _localSessionResetPending = false;
    if (_IsFocusSessionCurrent(_CaptureFocusSessionToken()))
    {
        _SendHideCandidateWnd();
    }
    _ReleaseIdleDeferredProjection();
    _ScheduleDeferredKeyDownDrain();
    return true;
}

void TextService::_ResetSessionAfterFailure(DeferredKeyFailureKind kind)
{
    if (kind == DeferredKeyFailureKind::Stale)
    {
        return;
    }
    TIP_LOG(L"session-failure-reset kind={}", static_cast<int>(kind));
    const bool backspaceHoldArmed = _backspaceHoldArmed;
    _ClearDeferredKeyDowns();
    _backspaceHoldArmed = backspaceHoldArmed;

    if (kind == DeferredKeyFailureKind::Transport)
    {
        _MarkSessionDirty();
    }
    else if (kind == DeferredKeyFailureKind::Resync)
    {
        (void)_RequestLocalResync();
    }
}

// ---------------------------------------------------------------------------------------------------
// compartment 变化（CompartmentCallback）与外部切换
// ---------------------------------------------------------------------------------------------------

void TextService::OnCompartmentChanged(CompositionEngine::Compartment compartment, bool externalWrite)
{
    if (compartment == CompositionEngine::Compartment::KeyboardOpen && !IsImeOpen())
        _zhuyin.Finish(_client);
    if (compartment == CompositionEngine::Compartment::KeyboardOpen && externalWrite && _composing)
    {
        // CommitCompositionOnExternalKeyboardClose：语言栏 / 菜单从中文切到英文时先提交组合。
        _KEYSTROKE_STATE keyState{};
        keyState.Category = CATEGORY_COMPOSING;
        keyState.Function = FUNCTION_TOGGLE_IME_MODE;
        (void)_InvokeKeyHandler(0, L'\0', keyState, FANY_IME_NO_REQUEST_ID);
    }
    if (_activated && _clientId != 0)
    {
        _SendCurrentImeStatusSnapshot();
    }
    _NotifyStatusObserver();
}

void TextService::SendCaretStateSwitchEvent(UINT eventType, bool enabled, UINT trigger, bool capsLockEnabled)
{
    if (!SupportsCaretStateIndicator())
        return;
    int anchor[2] = {0, kInvalidCaretY};
    if (_client)
    {
        int point[2] = {0, 0};
        if (_client->CaretAnchor(point))
        {
            anchor[0] = point[0];
            anchor[1] = point[1];
        }
    }
    FanyImeNamedpipeData frame{};
    frame.event_type = eventType;
    frame.keycode = enabled ? 1u : 0u;
    if (eventType == FanyImePipeEventType::IMESwitch)
    {
        frame.wch = static_cast<FanyImeWireChar>(trigger);
        frame.modifiers_down = FanyImePipeFlags::EncodeImeSwitchCapsLockSnapshot(capsLockEnabled);
    }
    else if (eventType == FanyImePipeEventType::PuncSwitch)
    {
        frame.wch = _engine.GetIMEMode() ? 1 : 0;
    }
    frame.point[0] = anchor[0];
    frame.point[1] = anchor[1];
    _PostMainFrame(frame);
}

void TextService::NotifyServerImeToggleKey()
{
    UINT modifiers = CaptureIpcModifiers();
    if (KeyboardState::Current().Modifiers().shift)
        modifiers |= 0b001;
    else
        modifiers &= ~0b001u;
    std::uint64_t requestId = 0;
    (void)_SendKeyEvent(VK_SHIFT, L'\0', modifiers, nullptr, 0, &requestId);
}

// SendFullwidthPreferenceEventToUIProcessViaNamedPipe：keycode=全角，wch=日语。
void TextService::NotifyFullwidthPreference(bool fullwidth, bool japanese)
{
    if (_clientId == 0 || !_bound.mainConnected)
        return;
    FanyImeNamedpipeData frame{};
    frame.event_type = FanyImePipeEventType::FullwidthPreferenceChanged;
    frame.keycode = fullwidth ? 1u : 0u;
    frame.wch = japanese ? 1 : 0;
    _PostMainFrame(frame);
}

void TextService::SetImeOpenFromExternal(bool open)
{
    BindScope bind(this);
    _engine.SetKeyboardOpenFromExternal(open ? TRUE : FALSE);
    if (_composing && !open)
    {
        _HandleToogleIMEMode();
    }
}

void TextService::TogglePunctuationFromExternal()
{
    BindScope bind(this);
    _engine.SetPunctuationMode(_engine.GetPunctuationMode() ? FALSE : TRUE);
}

void TextService::ToggleDoubleSingleByteFromExternal()
{
    BindScope bind(this);
    _engine.SetDoubleSingleByteMode(_engine.GetDoubleSingleByteMode() ? FALSE : TRUE);
}
