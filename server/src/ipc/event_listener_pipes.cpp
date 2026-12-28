// macOS：参考实现 event_listener_pipes.cpp 的对应物。命名管道的监听/连接线程换成进程内传输
// （ipc/inproc_transport.h）登记的回调：
//   HandleClientConnect   ← RegisteredPipeMonitorThread 的注册段（两个反向端点 + worker 端初始配置帧）
//   HandleMainHello       ← MainPipeClientThread 收到第一帧（ClientHello）的那段
//   HandleMainFrame       ← MainPipeClientThread 循环体（激活/停用路由、按键与界面事件入队）
//   HandleClientDisconnect← MainPipeClientThread 退出循环后的清理 + 两个反向端点的注销
//   HandleAuxMessage      ← AuxPipeEventListenerLoopThread 的消息分发
// 帧的校验、路由与入队逐行保留参考实现的判断。
#include "ipc/event_listener_internal.h"
#include "settings/settings_launcher.h"
#include <Windows.h>
#include <string>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <cwchar>
#include <iterator>
#include <mutex>
#include <thread>
#include <unordered_map>
#include "ipc.h"
#include "ipc/focus_session_policy.h"
#include "ipc/inproc_transport.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include "fmt/xchar.h"
#include "global/globals.h"
#include "config/ime_config.h"
#include "settings/update_check.h"
#include "window/window_bridge_mac.h"
#include "log/candidate_diag_log.h"
#include "ime_service.h"
#include "voice-input/voice_input_service.h"

using namespace event_listener_detail;
using namespace FanyNamedPipe;

namespace
{
// 两个反向端点的注册号（参考实现里各自保存在 RegisteredPipeMonitorThread 的局部变量里）。
struct ReverseRegistrations
{
    uint64_t to_tsf = 0;
    uint64_t to_tsf_worker = 0;
};
std::mutex g_reverse_registrations_mutex;
std::unordered_map<uint64_t, ReverseRegistrations> g_reverse_registrations;

void LogClientLifecycle(const wchar_t *phase, uint64_t client_id, UINT event_type)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] client lifecycle: phase={}, client_id={}, event_type={}", phase, client_id,
                  event_type);
}

void LogClientRouting(uint64_t client_id, UINT event_type, bool is_active)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] client routing: client_id={}, event_type={}, is_active={}", client_id, event_type,
                  is_active);
}

void LogPipeEvent(const wchar_t *pipe_name, UINT event_type, UINT keycode, WCHAR wch, UINT modifiers_down)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] {} event: type={}, keycode={}, wch={}, modifiers={}", pipe_name, event_type, keycode,
                  static_cast<unsigned int>(wch), modifiers_down);
}

bool IsImplicitActivationEvent(UINT event_type)
{
    // A plain StatusSnapshot or compartment notification can be a delayed
    // background callback and must never steal routing from the focused TSF
    // client. A real key, and a FocusRestored the tip only emits after
    // ITfThreadMgr::IsThreadFocus confirmed ownership, are unambiguous.
    return event_type == FanyImePipeEventType::KeyEvent || event_type == FanyImePipeEventType::InputStateAction ||
           event_type == FanyImePipeEventType::FocusRestored;
}

// 参考实现：client_id 是 TSF 线程的 PID << 32 | TID，与前台窗口线程比对。macOS 上由前端报告当前拥有
// 键盘焦点的 IMK 控制器（ipc.cpp 的 PipeClientOwnsForegroundInput）。
bool IsForegroundInputThreadClient(uint64_t client_id)
{
    return PipeClientOwnsForegroundInput(client_id);
}

void SendFocusSessionReady(const PipeClientActivation &activation)
{
    if (!FanyImeIpc::CanSendFocusSessionReady(activation.client_id, activation.epoch, activation.focus_token))
    {
        return;
    }

    // This packet is an ordered focus-session fence on the same worker
    // endpoint used for candidate commits. The activation request id is a TSF
    // focus token and is echoed verbatim; unlike the Server-only epoch, it lets
    // TSF reject a buffered marker from an older focus session.
    SendToTsfWorkerThreadClientViaNamedpipe(activation.client_id, activation.epoch,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::FocusSessionReady,
                                            std::to_wstring(activation.focus_token));
}

void SendTemporaryJapanesePolicy(const PipeClientActivation &activation)
{
    if (activation.client_id == 0 || activation.epoch == 0)
    {
        return;
    }
    SendToTsfWorkerThreadClientViaNamedpipe(activation.client_id, activation.epoch,
                                            FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged,
                                            FanyNamedPipe::TemporaryJapanesePolicyPayload());
}

void SendInputModeState(const PipeClientActivation &activation)
{
    if (activation.client_id == 0 || activation.epoch == 0)
    {
        return;
    }

    // Input candidates use the Server's current session/config, whereas the
    // TSF language-bar icon is cached inside every host process.  Re-send the
    // authoritative mode at focus/activation boundaries so a background host
    // that missed the original broadcast cannot retain a stale Japanese or
    // Chinese icon indefinitely.
    SendToTsfWorkerThreadClientViaNamedpipe(activation.client_id, activation.epoch,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::InputModeChanged,
                                            GetActiveInputMode() == "japanese" ? L"1" : L"0");
    SendTemporaryJapanesePolicy(activation);
    SendLanguageSwitchState(activation.client_id, activation.epoch);
}

bool IsKnownMainPipeEvent(UINT event_type)
{
    switch (event_type)
    {
    case FanyImePipeEventType::InputStateAction:
    case FanyImePipeEventType::KeyEvent:
    case FanyImePipeEventType::HideCandidateWnd:
    case FanyImePipeEventType::ShowCandidateWnd:
    case FanyImePipeEventType::MoveCandidateWnd:
    // LangbarRightClick is Aux-only (session-less UI); do not accept on Main.
    case FanyImePipeEventType::IMESwitch:
    case FanyImePipeEventType::PuncSwitch:
    case FanyImePipeEventType::DoubleSingleByteSwitch:
    case FanyImePipeEventType::FullwidthPreferenceChanged:
    case FanyImePipeEventType::ClientHello:
    case FanyImePipeEventType::ClientActivated:
    case FanyImePipeEventType::ClientDeactivated:
    case FanyImePipeEventType::StatusSnapshot:
    case FanyImePipeEventType::ClientSuspended:
    case FanyImePipeEventType::FocusRestored:
    case FanyImePipeEventType::HideCaretState:
    case FanyImePipeEventType::VoiceInsertReceipt:
        return true;
    default:
        return false;
    }
}

bool IsValidMainPipeFrame(const FanyImeNamedpipeData &pipe_data)
{
    if (!IsKnownMainPipeEvent(pipe_data.event_type) || pipe_data.pinyin_length < 0 ||
        pipe_data.pinyin_length >= static_cast<int>(std::size(pipe_data.pinyin_string)) ||
        pipe_data.pinyin_string[std::size(pipe_data.pinyin_string) - 1] != u'\0' ||
        pipe_data.pinyin_string[pipe_data.pinyin_length] != u'\0')
    {
        return false;
    }

    if ((pipe_data.event_type == FanyImePipeEventType::StatusSnapshot ||
         pipe_data.event_type == FanyImePipeEventType::FocusRestored) &&
        (pipe_data.keycode > 1 || pipe_data.modifiers_down > 1 || pipe_data.pinyin_length > 1))
    {
        return false;
    }
    if ((pipe_data.event_type == FanyImePipeEventType::KeyEvent ||
         pipe_data.event_type == FanyImePipeEventType::InputStateAction) &&
        pipe_data.request_id == 0)
    {
        return false;
    }
    if (pipe_data.event_type == FanyImePipeEventType::VoiceInsertReceipt &&
        (pipe_data.request_id == 0 || pipe_data.keycode > 1 || pipe_data.pinyin_length != 0))
    {
        return false;
    }
    if (pipe_data.event_type == FanyImePipeEventType::ClientActivated && pipe_data.request_id == 0)
    {
        // FocusSessionReady can never acknowledge token zero. Reject the
        // activation instead of creating a server epoch that TSF cannot fence.
        return false;
    }
    if (pipe_data.event_type == FanyImePipeEventType::FullwidthPreferenceChanged &&
        (pipe_data.keycode > 1 || pipe_data.wch > 1 || pipe_data.request_id != 0))
    {
        return false;
    }
    return true;
}

// 进程内新增：一个 KeyEvent / InputStateAction 在路由阶段没有入队（客户端不活跃、能力不支持……），
// 它不会再有任何回复，立刻告诉前端（见 inproc_transport.h 的 OnRequestSettled）。
void SettleUnroutedKey(uint64_t client_id, const FanyImeNamedpipeData &frame)
{
    if (frame.event_type == FanyImePipeEventType::KeyEvent ||
        frame.event_type == FanyImePipeEventType::InputStateAction)
    {
        FanyImeInproc::DeliverRequestSettled(client_id, frame.request_id);
    }
}

// RegisteredPipeMonitorThread 在 worker 端点注册成功后推送的全套配置帧。
void SendInitialWorkerConfiguration(uint64_t client_id)
{
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::PagingCommaPeriodChanged,
                                            FormatPagingCommaPeriodWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationChanged,
                                            GetConfiguredSmartPunctuationEnabled() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationSpaceConvertChanged,
        GetConfiguredSmartPunctuationSpaceConvertEnabled() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectDigitChanged,
        GetConfiguredSmartPunctuationDirectDigitEnabled() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationDirectLetterChanged,
        GetConfiguredSmartPunctuationDirectLetterEnabled() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::SmartPunctuationRepeatToChineseChanged,
        GetConfiguredSmartPunctuationRepeatToChineseEnabled() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::PairedPunctuationChanged,
                                            GetConfiguredPairedPunctuationEnabled() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::FullwidthFollowsLanguageChanged,
        FormatFullwidthFollowsLanguageWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::DiscardSpellingOnBlurChanged,
        GetConfiguredDiscardSpellingOnBlurEnabled() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::EnumerationCommaKeysChanged,
                                            FormatEnumerationCommaWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::HorizontalArrowSelectionChanged,
        FormatHorizontalArrowSelectionWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::MicrosoftShuangpinChanged,
                                            IsConfiguredShuangpinSemicolonFinal() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeChanged,
                                            FormatMidSentenceHelpcodeWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeSemicolonChanged,
        FormatMidSentenceHelpcodeSemicolonWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeChanged,
                                            FormatDirectHelpcodeWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::DirectHelpcodeEndTriggerChanged,
        FormatDirectHelpcodeEndTriggerWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::PagingHelpcodeKeysChanged,
        FormatPagingHelpcodeWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::VModeChanged,
                                            FormatVModeWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::ChineseAsciiSpacingChanged,
        FormatChineseAsciiSpacingWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::CandidateSelectKeysChanged,
        FormatCandidateSelectKeysWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(
        client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::MidSentenceHelpcodeUppercaseChanged,
        FormatMidSentenceHelpcodeUppercaseWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::EndHelpcodeTriggersChanged,
                                            FormatEndHelpcodeTriggersWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::InputModeChanged,
                                            GetActiveInputMode() == "japanese" ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(client_id, FanyImeWorkerReplyType::TemporaryJapanesePolicyChanged,
                                            FanyNamedPipe::TemporaryJapanesePolicyPayload());
    SendLanguageSwitchState(client_id);
    SendToTsfWorkerThreadClientViaNamedpipe(client_id, Global::DataFromServerMsgTypeToTsfWorkerThread::CapsLockChanged,
                                            GetServerCapsLockState() != 0 ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::TsfDiagnosticLogChanged,
                                            GetConfiguredTsfDiagnosticLogEnabled() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::PunctuationLockChanged,
                                            FormatPunctuationLockWorkerPayload());
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::StatisticsEnabledChanged,
                                            GetConfiguredStatisticsEnabled() ? L"1" : L"0");
    SendToTsfWorkerThreadClientViaNamedpipe(client_id,
                                            Global::DataFromServerMsgTypeToTsfWorkerThread::AiContextUploadChanged,
                                            GetConfiguredAiAssistant().enabled ? L"1" : L"0");
}

bool HandleClientConnect(uint64_t client_id)
{
    // 参考实现的顺序：两个反向端点先连上（各自写 PipeReady），worker 端随后收到全套配置帧，
    // 之后 Main 才能发 hello。
    const uint64_t to_tsf = RegisterToTsfPipeClient(client_id);
    if (to_tsf == 0)
    {
        return false;
    }
    const uint64_t worker = RegisterToTsfWorkerThreadPipeClient(client_id);
    if (worker == 0)
    {
        const PipeClientUnregisterResult result =
            UnregisterPipeClientHandle(client_id, FanyImePipeRole::ToTsf, to_tsf);
        FanyNamedPipe::EnqueuePipeSessionInvalidatedTask(client_id, result.deactivation_epoch);
        return false;
    }
    {
        std::lock_guard lock(g_reverse_registrations_mutex);
        g_reverse_registrations[client_id] = {to_tsf, worker};
    }
    SendInitialWorkerConfiguration(client_id);
    return true;
}

uint64_t HandleMainHello(uint64_t clientId, const FanyImeNamedpipeData &pipeData)
{
    if (!IsValidMainPipeFrame(pipeData))
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] rejected malformed main-pipe frame: type={}, client_id={}, pinyin_length={}",
                      pipeData.event_type, pipeData.client_id, pipeData.pinyin_length);
        return 0;
    }
    if (pipeData.event_type != FanyImePipeEventType::ClientHello || pipeData.client_id == 0 ||
        pipeData.client_id != clientId)
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] rejected main pipe without a valid hello: type={}, client_id={}",
                      pipeData.event_type, pipeData.client_id);
        return 0;
    }
    LogClientLifecycle(L"hello", clientId, pipeData.event_type);
    const uint64_t mainRegistrationId = RegisterMainPipeClient(clientId);
    if (mainRegistrationId == 0)
    {
        return 0;
    }
    if (!NegotiateMainPipeClient(pipeData, mainRegistrationId))
    {
        const PipeClientUnregisterResult result =
            UnregisterPipeClientHandle(clientId, FanyImePipeRole::Main, mainRegistrationId);
        (void)result;
        return 0;
    }
    return mainRegistrationId;
}

bool HandleMainFrame(uint64_t clientId, uint64_t mainRegistrationId, const FanyImeNamedpipeData &pipeData)
{
    if (!IsValidMainPipeFrame(pipeData))
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] rejected malformed main-pipe frame: type={}, client_id={}, pinyin_length={}",
                      pipeData.event_type, pipeData.client_id, pipeData.pinyin_length);
        return false;
    }
    if (pipeData.client_id != clientId)
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] rejected client-id change on main pipe: pinned={}, received={}", clientId,
                      pipeData.client_id);
        return false;
    }
    if (!IsPipeClientRegistrationCurrent(clientId, FanyImePipeRole::Main, mainRegistrationId))
    {
        return false;
    }
    if (pipeData.event_type == FanyImePipeEventType::ClientHello)
    {
        // A repeated hello from the same pinned connection is harmless.
        return true;
    }
    if (pipeData.event_type == FanyImePipeEventType::VoiceInsertReceipt)
    {
        if (ClientNegotiatedVoiceInsertReceipt(clientId))
            VoiceInput::RecordTsfInsertReceipt(clientId, pipeData.request_id, pipeData.keycode == 1);
        return true;
    }
    if (pipeData.event_type == FanyImePipeEventType::ClientActivated)
    {
        LogClientLifecycle(L"activated", clientId, pipeData.event_type);
        const PipeClientActivation activation =
            ActivatePipeClient(clientId, mainRegistrationId, true, pipeData.request_id, true);
        // client_id 0 means the reverse pipes never reported ready inside the
        // 100ms budget, so the whole packet is about to be discarded.
        SendInputModeState(activation);
        SendFocusSessionReady(activation);
        if (activation.changed)
        {
            EnqueueTask(TaskType::ClientActivated, pipeData, activation.epoch);
        }
        return true;
    }
    if (FanyImePipeEventType::IsRouteDeactivation(pipeData.event_type))
    {
        const bool terminalDeactivation = FanyImePipeEventType::IsTerminalDeactivation(pipeData.event_type);
        LogClientLifecycle(terminalDeactivation ? L"deactivated" : L"suspended", clientId, pipeData.event_type);
        uint64_t deactivationEpoch = DeactivatePipeClient(clientId, mainRegistrationId);
        if (terminalDeactivation && deactivationEpoch == 0)
        {
            // ClientSuspended may already have put routing into the
            // inactive state. Preserve exact terminal cleanup for that
            // owner; a subsequent activation makes this task stale.
            deactivationEpoch = ResolvePipeClientTerminalDeactivationEpoch(clientId);
        }
        if (terminalDeactivation && deactivationEpoch == 0 && IsForegroundInputThreadClient(clientId))
        {
            // Routing is owned by some other client — one that never
            // suspended, or one that suspended after this client did.
            // Ownership alone would drop this event and leave the toolbar up
            // after the user switched input methods in the window they are
            // looking at. A background TIP unloading still cannot hide it.
            deactivationEpoch = DeactivatePipeRouteForForegroundClient(clientId, mainRegistrationId);
            CAND_DIAG_LOGF(L"terminal deactivation accepted from foreground non-owner client={} epoch={}", clientId,
                           deactivationEpoch);
        }
        if (deactivationEpoch != 0)
        {
            EnqueueTask(terminalDeactivation ? TaskType::ClientDeactivated : TaskType::ClientSuspended, pipeData,
                        deactivationEpoch);
        }
        return true;
    }

    if (pipeData.event_type == FanyImePipeEventType::InputStateAction &&
        (!ClientNegotiatedInputStateShortcuts(clientId) ||
         pipeData.keycode != static_cast<unsigned>(FanyImeInputStateShortcuts::Action::EnglishCandidates)))
    {
        SettleUnroutedKey(clientId, pipeData);
        return true;
    }

    PipeClientActivation activation = GetActivePipeClient();
    if (IsImplicitActivationEvent(pipeData.event_type))
    {
        activation = ActivatePipeClient(clientId, mainRegistrationId, false);
        // A real key can be the first observable foreground signal after
        // focus returns, before an explicit activation was replayed.
        // FocusRestored plays the same role when document focus returns to a
        // client that never lost its session and therefore never re-activates.
        // Fence the worker stream before enqueueing the corresponding task.
        // Publish key-classification policy before opening the client's key gate.
        // Only FocusRestored re-sends the whole mode state (and its language-bar refresh).
        if (pipeData.event_type == FanyImePipeEventType::FocusRestored)
        {
            SendInputModeState(activation);
        }
        else if (activation.changed)
        {
            SendTemporaryJapanesePolicy(activation);
        }
        SendFocusSessionReady(activation);
        if (activation.changed)
        {
            EnqueueTask(TaskType::ClientActivated, pipeData, activation.epoch);
        }
    }

    const bool isActiveClient =
        activation.client_id == clientId && activation.epoch != 0 && IsActivePipeClient(clientId, activation.epoch);
    LogClientRouting(clientId, pipeData.event_type, isActiveClient);
    if (!isActiveClient)
    {
        FANY_IPC_LOGF(L"[msime]: [ipc] ignored inactive main-pipe event: client_id={}, type={}", clientId,
                      pipeData.event_type);
        CAND_DIAG_LOGF(L"main-pipe event ignored inactive client={} type={} request={}", clientId, pipeData.event_type,
                       pipeData.request_id);
        SettleUnroutedKey(clientId, pipeData);
        return true;
    }

    LogPipeEvent(L"main-pipe", pipeData.event_type, pipeData.keycode, static_cast<WCHAR>(pipeData.wch),
                 pipeData.modifiers_down);
    switch (pipeData.event_type)
    {
    case FanyImePipeEventType::InputStateAction:
    case FanyImePipeEventType::KeyEvent: {
        CAND_DIAG_LOGF(L"main-pipe KeyEvent received request={} keycode=0x{:X} wch=U+{:04X}", pipeData.request_id,
                       pipeData.keycode, static_cast<unsigned>(pipeData.wch));
        EnqueueTask(TaskType::ImeKeyEvent, pipeData, activation.epoch);
        break;
    }

    case FanyImePipeEventType::HideCandidateWnd: {
        EnqueueTask(TaskType::HideCandidate, pipeData, activation.epoch);
        break;
    }

    case FanyImePipeEventType::HideCaretState: {
        EnqueueTask(TaskType::HideCaretState, pipeData, activation.epoch);
        break;
    }

    case FanyImePipeEventType::ShowCandidateWnd: {
        EnqueueTask(TaskType::ShowCandidate, pipeData, activation.epoch);
        break;
    }

    case FanyImePipeEventType::MoveCandidateWnd: {
        EnqueueTask(TaskType::MoveCandidate, pipeData, activation.epoch);
        break;
    }

    case FanyImePipeEventType::IMESwitch: {
        EnqueueTask(TaskType::IMESwitch, pipeData, activation.epoch);
        break;
    }

    case FanyImePipeEventType::PuncSwitch: {
        EnqueueTask(TaskType::PuncSwitch, pipeData, activation.epoch);
        break;
    }

    case FanyImePipeEventType::DoubleSingleByteSwitch: {
        EnqueueTask(TaskType::DoubleSingleByteSwitch, pipeData, activation.epoch);
        break;
    }

    case FanyImePipeEventType::FullwidthPreferenceChanged: {
        EnqueueTask(TaskType::FullwidthPreferenceChanged, pipeData, activation.epoch);
        break;
    }

    case FanyImePipeEventType::StatusSnapshot:
    case FanyImePipeEventType::FocusRestored: {
        // The ownership claim was already consumed above; the payload is
        // identical, so both feed the same toolbar update.
        EnqueueTask(TaskType::StatusSnapshot, pipeData, activation.epoch);
        // A plain StatusSnapshot is also emitted by hosts that do not produce
        // a document-focus transition. Replying here makes that path converge
        // too. FocusRestored was already answered above, so avoid a duplicate
        // worker frame.
        if (pipeData.event_type == FanyImePipeEventType::StatusSnapshot)
        {
            SendInputModeState(activation);
        }
        break;
    }
    }
    return true;
}

void HandleClientDisconnect(uint64_t clientId, uint64_t mainRegistrationId)
{
    VoiceInput::AbandonTsfInsertReceipts(clientId);
    // MainPipeClientThread 退出循环后的那段。
    if (mainRegistrationId != 0)
    {
        const PipeClientUnregisterResult unregisterResult =
            UnregisterPipeClientHandle(clientId, FanyImePipeRole::Main, mainRegistrationId);
        if (unregisterResult.removed)
        {
            ForgetClientStatusSnapshot(clientId);
        }
        uint64_t disconnectEpoch = unregisterResult.deactivation_epoch;
        if (disconnectEpoch == 0 && unregisterResult.removed)
        {
            // A process can disconnect its Main pipe after it suspended the route.
            // Reuse only that owner's inactive epoch; a replacement Main that has
            // already activated makes this terminal cleanup stale.
            disconnectEpoch = ResolvePipeClientTerminalDeactivationEpoch(clientId);
        }
        if (disconnectEpoch != 0)
        {
            FanyImeNamedpipeData disconnectData = {};
            disconnectData.event_type = FanyImePipeEventType::ClientSuspended;
            disconnectData.client_id = clientId;
            EnqueueTask(TaskType::ClientSuspended, disconnectData, disconnectEpoch);
        }
    }

    // 两个 RegisteredPipeMonitorThread 退出时的注销。
    ReverseRegistrations reverse;
    {
        std::lock_guard lock(g_reverse_registrations_mutex);
        const auto it = g_reverse_registrations.find(clientId);
        if (it != g_reverse_registrations.end())
        {
            reverse = it->second;
            g_reverse_registrations.erase(it);
        }
    }
    if (reverse.to_tsf != 0)
    {
        const PipeClientUnregisterResult result =
            UnregisterPipeClientHandle(clientId, FanyImePipeRole::ToTsf, reverse.to_tsf);
        EnqueuePipeSessionInvalidatedTask(clientId, result.deactivation_epoch);
    }
    if (reverse.to_tsf_worker != 0)
    {
        const PipeClientUnregisterResult result =
            UnregisterPipeClientHandle(clientId, FanyImePipeRole::ToTsfWorkerThread, reverse.to_tsf_worker);
        EnqueuePipeSessionInvalidatedTask(clientId, result.deactivation_epoch);
    }
}

void WriteTsfDiagnosticLines(const std::wstring &payload)
{
    // 参考实现 TsfDiagnosticPipeEventListenerLoopThread 的分行写入；帧校验（来源进程、长度）在进程内
    // 不需要。
    if (!GetConfiguredTsfDiagnosticLogEnabled())
    {
        return;
    }
    size_t start = 0;
    while (start < payload.size())
    {
        const size_t end = payload.find(L'\n', start);
        const size_t length = end == std::wstring::npos ? payload.size() - start : end - start;
        if (length != 0)
        {
            DiagnosticLog::WriteTsf(payload.substr(start, length));
        }
        if (end == std::wstring::npos)
        {
            break;
        }
        start = end + 1;
    }
}
} // namespace

namespace event_listener_detail
{
void WakeNamedPipeListenersForShutdown()
{
    // 没有阻塞在 ConnectNamedPipe 上的监听线程了；StopInprocTransport 负责排空 server 线程。
}
} // namespace event_listener_detail

namespace FanyNamedPipe
{
bool StartInprocTransport()
{
    FanyImeInproc::SetTsfDiagnosticSink(WriteTsfDiagnosticLines);
    FanyImeInproc::MainFrameHandlers handlers;
    handlers.connect = HandleClientConnect;
    handlers.hello = HandleMainHello;
    handlers.frame = HandleMainFrame;
    handlers.disconnect = HandleClientDisconnect;
    return FanyImeInproc::StartServerThread(std::move(handlers));
}

void StopInprocTransport()
{
    FanyImeInproc::StopServerThread();
    FanyImeInproc::SetTsfDiagnosticSink(nullptr);
    ShutdownPipeClients();
    std::lock_guard lock(g_reverse_registrations_mutex);
    g_reverse_registrations.clear();
}

void NotifyInputMethodDeselected()
{
    // 排在各控制器已投递的帧之后。
    FanyImeInproc::PostToServerThread([] {
        const uint64_t epoch = RetirePipeRouteForInputMethodSwitch();
        if (epoch == 0)
        {
            return;
        }
        FanyImeNamedpipeData pipeData = {};
        pipeData.event_type = FanyImePipeEventType::ClientDeactivated;
        EnqueueTask(TaskType::ClientDeactivated, pipeData, epoch);
    });
}

void BroadcastWorkerConfiguration()
{
    std::vector<uint64_t> clients;
    {
        std::lock_guard lock(g_reverse_registrations_mutex);
        for (const auto &[client_id, registrations] : g_reverse_registrations)
        {
            (void)registrations;
            clients.push_back(client_id);
        }
    }
    for (const uint64_t client_id : clients)
    {
        SendInitialWorkerConfiguration(client_id);
    }
}

void HandleAuxMessage(const std::wstring &message)
{
    FANY_IPC_LOGF(L"[msime]: [ipc] aux-pipe message: {}", message);

    // Aux normally carries session-less UI notifications. Terminal
    // deactivation is the one lifecycle exception: it is a bounded,
    // token-checked fallback for a failed Main-pipe teardown write.
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    if (swscanf(message.c_str(), L"LangbarRightClick|%d|%d|%d|%d", &left, &top, &right, &bottom) == 4)
    {
        FanyImeNamedpipeData pipeData = {};
        pipeData.event_type = FanyImePipeEventType::LangbarRightClick;
        pipeData.point[0] = left;
        pipeData.point[1] = top;
        pipeData.keycode = static_cast<UINT>(right);
        pipeData.modifiers_down = static_cast<UINT>(bottom);
        // client_id/epoch stay 0 so WorkerThread skips active-client
        // gating and never activates a suspended TIP for a menu click.
        EnqueueTask(TaskType::LangbarRightClick, pipeData, 0);
    }
    else if (message == L"OpenKeyboardPanel")
    {
        OpenKeyboardPanelApplication();
    }
    else if (message == L"OpenHandwritingPanel")
    {
        OpenHandwritingPanelApplication();
    }
    else if (message == L"RestartServer")
    {
        // Settings runs in its own process, so the restart it offers for
        // backend changes travels the Aux channel. macOS: the input method
        // process exits and the text input system relaunches it on demand.
        RestartServerProcess();
    }
    else if (message == L"StopServerForBackup")
    {
        // A user-data import is about to replace config, statistics, skins
        // and models. Stop writing and exit; nothing relaunches the process
        // until a client asks for the input method again.
        RequestImeServiceExit(0);
    }
    else if (message.rfind(L"InstallUpdate|", 0) == 0)
    {
        // 用户在弹窗里同意安装新版本。安装包本身由 Server 在退出前拉起：路径只认数据目录里校验过的
        // 那一份，消息里的文件名只用于核对，不直接当成路径信任。
        const std::wstring installer = message.substr(std::wstring(L"InstallUpdate|").size());
        update_check::LaunchPendingInstaller(installer);
        RestartServerProcess();
    }
    else if (message == L"ConfigChanged" || message == L"InputSchemeChanged" || message == L"CandidateSkinRefresh")
    {
        const UINT configMessage = message == L"InputSchemeChanged" ? WM_APPLY_IME_INPUT_SCHEME : WM_APPLY_IME_CONFIG;
        const WPARAM configWParam = message == L"CandidateSkinRefresh" ? 1 : 0;
        const HWND candidateWindow = ::global_hwnd;
        if (candidateWindow && IsWindow(candidateWindow))
        {
            PostMessage(candidateWindow, configMessage, configWParam, 0);
        }
        else
        {
            // The next startup load reads the already-persisted
            // config. Explicit invalidation also prevents an early
            // cached timestamp from suppressing that convergence.
            InvalidateImeConfigWriteTime();
        }
    }
    else if (message == L"ClearDictCache")
    {
        // macOS 新增（server-core 约定）：参考实现的设置进程直接 PostMessage(WM_CLS_DICT_CACHE) 给候选窗。
        const HWND candidateWindow = ::global_hwnd;
        if (candidateWindow && IsWindow(candidateWindow))
        {
            PostMessage(candidateWindow, WM_CLS_DICT_CACHE, 0, 0);
        }
        else
        {
            EnqueueResetInputSessionCacheTask();
        }
    }
    else
    {
        unsigned long long clientId = 0;
        unsigned long long focusToken = 0;
        if (swscanf(message.c_str(), L"TerminalDeactivation|%llu|%llu", &clientId, &focusToken) == 2)
        {
            const uint64_t deactivationEpoch =
                DeactivatePipeClientByFocusToken(static_cast<uint64_t>(clientId), static_cast<uint64_t>(focusToken));
            if (deactivationEpoch != 0)
            {
                FanyImeNamedpipeData pipeData = {};
                pipeData.event_type = FanyImePipeEventType::ClientDeactivated;
                pipeData.client_id = static_cast<uint64_t>(clientId);
                EnqueueTask(TaskType::ClientDeactivated, pipeData, deactivationEpoch);
            }
        }
    }
}
} // namespace FanyNamedPipe
