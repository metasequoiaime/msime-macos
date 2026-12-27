#pragma once

// 参考实现 windows/src 的 CMetasequoiaIME（TSF 文本服务）在 macOS 上的移植：一个 IMK 控制器对应一个
// TextService（参考实现：一个 TSF 线程对应一个 CMetasequoiaIME）。纯 C++，IMK 的部分在 imk/ 下。
//
// 文件对应关系：
//   text_service.cpp            MetasequoiaIME.cpp（激活 / 停用 / 本地重置）、Ipc.cpp 的客户端一侧
//                               （握手、焦点会话、回复缓存）、MetasequoiaIME_IpcWorker.cpp（worker 帧）
//   text_service_keys.cpp       KeyEventSink.cpp、KeyEventSink_DeferredKeys.cpp、KeyEventSink_Hotkeys.cpp、
//                               MetasequoiaIME_WindowProc.cpp 与 MetasequoiaIME_AsyncRequests.cpp 的按键回复部分
//   text_service_handlers.cpp   KeyHandler.cpp、KeyStateCategory.cpp、CandidateListUIPresenter.cpp 的处理函数、
//                               Composition.cpp、EndComposition.cpp（组字、上屏、智能标点、成对标点）
//
// 与参考实现的结构性差别（其余逐行对应，函数名保留参考实现的写法）：
//   * 没有 TSF edit session：IMK 的客户端在主线程上随时可读写，_InvokeKeyHandler 同步执行处理函数。
//   * 没有回复超时：参考实现读回复要等 50ms（软等待）或 1500ms（上屏窗口）；进程内传输在 worker 处理完
//     一个键后发 OnRequestSettled（ipc/inproc_transport.h），需要回复的键等到它再运行处理函数，之后读不到
//     的回复就是「server 没有回复」。等待期间按到的键照参考实现进延迟队列，按投影状态分类。
//   * 宿主文档换成 TextClient（text_client.h），组合换成 IMK 的 marked text。

#include <Windows.h>

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "composition_engine.h"
#include "key_input.h"
#include "key_policies.h"
#include "text_client.h"
#include "zhuyin_input.h"
#include "tip_defs.h"
#include "tip_session.h"
#include "engine/contracts/chinese_ascii_spacing.h"
#include "engine/contracts/windows_ipc.h"
#include "engine/contracts/romaji_preedit.h"

struct CreatingWordPayload
{
    std::wstring remaining_raw;
    std::wstring word;
    std::wstring display_preedit;
    bool has_caret = false;
    size_t caret = 0;
};
bool ParseCreatingWordPayload(const std::wstring &data, CreatingWordPayload &payload);

class TextService final : public CompositionEngine::Host
{
  public:
    // 状态变化通知（IMK 层用来刷新菜单勾选与输入模式图标）。
    using StatusObserver = std::function<void()>;

    explicit TextService(TextClient *client);
    ~TextService() override;
    TextService(const TextService &) = delete;
    TextService &operator=(const TextService &) = delete;

    // IMK 每次 activateServer 都可能换一个客户端对象。
    void SetClient(TextClient *client);
    TextClient *Client() const
    {
        return _client;
    }
    void SetStatusObserver(StatusObserver observer)
    {
        _statusObserver = std::move(observer);
    }

    // ---- 生命周期（docs/porting-log.md「激活生命周期」）----
    // activateServer：ActivateEx + OnSetFocus（第一次）/ 文档焦点回到本服务（之后）。
    void Activate();
    // deactivateServer：焦点离开（OnKillThreadFocus），组合先上屏。
    void Deactivate();
    // 用户把输入源切走（TIS 选中的输入源不再是本输入法）：参考实现的 Deactivate（ClientDeactivated）。
    void TerminalDeactivate();
    // IMK commitComposition：宿主要求立刻结束组合（点击别处、切换文档……）。
    void CommitComposition();

    // ---- 按键 ----
    // 返回 true 表示吃掉（宿主收不到这个事件）。
    bool HandleKey(const KeyInput &input);

    // ---- 菜单 / 外部切换（参考实现：语言栏按钮、工具栏点击写 compartment）----
    void SetImeOpenFromExternal(bool open);
    void TogglePunctuationFromExternal();
    void ToggleDoubleSingleByteFromExternal();
    bool IsImeOpen() const;
    bool IsPunctuationChinese() const;
    bool IsFullWidth() const;
    bool IsJapaneseMode() const;

    // ---- 观察（测试与诊断）----
    bool IsComposing() const
    {
        return _composing || _zhuyin.Composing();
    }
    const std::wstring &CompositionText() const
    {
        return _compositionText;
    }
    const std::wstring &KeystrokeBuffer() const
    {
        return _engine.GetKeystrokeBuffer();
    }
    CANDIDATE_MODE CandidateMode() const
    {
        return _candidateMode;
    }
    bool HasPendingKeys() const
    {
        return !_deferredKeyDowns.empty() || _hasDeferredKeyInFlight;
    }
    bool IsFocusSessionReady() const;
    std::uint64_t ClientId() const
    {
        return _clientId;
    }
    std::uint32_t NegotiatedCapabilities() const
    {
        return _bound.negotiatedCapabilities;
    }
    const std::wstring &CreatingWord() const
    {
        return _wordForCreatingWord;
    }

    // ---- CompositionEngine::Host ----
    bool HostIsComposing() const override
    {
        return _composing;
    }
    void HostClearPairedPunctuationStack() override
    {
        _ClearPairedPunctuationStack();
    }
    void OnCompartmentChanged(CompositionEngine::Compartment compartment, bool externalWrite) override;
    void SendCaretStateSwitchEvent(UINT eventType, bool enabled, UINT trigger, bool capsLockEnabled) override;
    FanyImeTemporaryJapanese::Policy TemporaryJapanesePolicy() const override
    {
        return _bound.temporaryJapanesePolicy;
    }
    void NotifyServerImeToggleKey() override;
    void NotifyFullwidthPreference(bool fullwidth, bool japanese) override;

    // ---- 传输回调（Connection 转进来，都在主线程）----
    void _OnReply(std::uint32_t msgType, std::uint64_t requestId, const std::wstring &payload);
    void _OnWorker(std::uint32_t msgType, const std::wstring &payload);
    void _OnRequestSettled(std::uint64_t requestId);
    void _OnDisconnected();

  private:
    class Connection;
    friend class Connection;

    enum class KeyDownDispatchResult
    {
        Complete,
        AwaitingCompletion,
        Superseded,
        TransportFailed,
    };

    struct DeferredKeyDown
    {
        enum class Kind
        {
            KeyDown,
            ApplicationText,
            PreservedKey,
        };
        Kind kind = Kind::KeyDown;
        UINT vk = 0;
        bool repeat = false;
        WCHAR translatedWch = 0;
        UINT modifiersDown = 0;
        _KEYSTROKE_STATE keyState{};
        CompositionEngine::PreservedKey preservedKey = CompositionEngine::PreservedKey::None;
        std::uint64_t focusGeneration = 0;
        std::chrono::steady_clock::time_point queuedAt{};
    };

    // 参考实现 AsyncKeyRequest：一个已经发给 server、等它处理完再应用的键。
    struct PendingKeyRequest
    {
        enum class Kind
        {
            KeyHandler,        // _InvokeKeyHandler（普通处理函数，读软回复）
            FinalizeCandidate, // WM_AsyncFinalizeCandidate
            PunctuationCommit, // WM_AsyncPunctuationCommit
            NumberCommit,      // WM_AsyncNumberCandidateCommit
            ServerCandidateKey,
            LanguageSwitchMode,
        };
        Kind kind = Kind::KeyHandler;
        std::uint64_t requestId = FANY_IME_NO_REQUEST_ID;
        UINT code = 0;
        WCHAR wch = 0;
        _KEYSTROKE_STATE keyState{};
        std::wstring prefetchedText;
        std::uint64_t focusToken = 0;
        std::uint64_t compositionEpoch = 0;
        std::uint64_t deferredReplayToken = 0;
        std::uint64_t timerGeneration = 0;
    };

    struct ServerReply
    {
        std::uint32_t msgType = FanyImeReplyType::Normal;
        std::wstring text;
    };

    struct SmartPunctuationAction
    {
        enum class Kind
        {
            None,
            ChineseCommitted,
            AsciiConverted,
        };
        Kind kind = Kind::None;
        WCHAR triggerKey = 0;
        WCHAR chineseLeft = 0;
        WCHAR asciiLeft = 0;
        WCHAR beforeChar = 0;
        std::chrono::steady_clock::time_point tick{};
        std::uint64_t focusToken = 0;
        std::string foregroundApp;
    };

    struct PairedPunctuationEntry
    {
        WCHAR opening = 0;
        WCHAR closing = 0;
        std::uint64_t focusToken = 0;
        // 另一半是当场写进去的，跨过它之前要能从文档里读到它。
        bool requiresReadback = false;
    };

    // ---------------- 传输与焦点会话（Ipc.cpp 客户端一侧）----------------
    bool _EnsureConnected();
    void _CloseConnection();
    void _SendHello();
    bool _PostMainFrame(FanyImeNamedpipeData frame);
    void _RequireFocusActivation();
    void _MarkFocusLost();
    bool _EnsureFocusSessionActivated();
    bool _IsExpectedWorkerFocusAcknowledged() const;
    void _MarkSessionDirty();
    std::uint64_t _NextRequestId();
    // 发键：成功返回 true 并给出 request id。
    bool _SendKeyEvent(UINT code, WCHAR wch, UINT modifiersDown, const int *point, unsigned inputStateAction,
                       std::uint64_t *requestId);
    void _SendShowCandidateWnd();
    void _SendMoveCandidateWnd();
    void _SendHideCandidateWnd();
    void _SendHideCaretState();
    void _SendClientActivated(std::uint64_t focusToken);
    void _SendClientSuspended();
    void _SendClientDeactivated(std::uint64_t focusToken);
    void _SendStatusSnapshot(bool assertsFocusOwnership);
    ServerReply _TryReadReply(std::uint64_t requestId);
    ServerReply _TryReadCommitReply(std::uint64_t requestId);
    void _ResetReplyState();

    // ---------------- 激活与本地重置（MetasequoiaIME.cpp）----------------
    std::uint64_t _CaptureFocusSessionToken() const;
    bool _IsFocusSessionCurrent(std::uint64_t focusToken) const;
    std::uint64_t _CaptureCompositionEpoch() const
    {
        return _compositionEpoch;
    }
    bool _IsCompositionEpochCurrent(std::uint64_t epoch) const
    {
        return epoch != 0 && epoch == _compositionEpoch;
    }
    void _BumpCompositionEpoch();
    void _RequestLocalSessionReset();
    bool _RequestLocalResync();
    void _LocalReset();
    void _ResetSessionAfterFailure(DeferredKeyFailureKind kind);
    void _SendCurrentImeStatusSnapshot(bool assertsFocusOwnership = false);
    void _NotifyStatusObserver();

    // ---------------- 按键（KeyEventSink*.cpp）----------------
    bool _OnKeyDown(const KeyInput &input);
    bool _OnKeyUp(const KeyInput &input);
    void _OnModifier(const KeyInput &input);
    BOOL _IsKeyEaten(UINT codeIn, WCHAR translatedWch, UINT *pCodeOut, WCHAR *pwch, _KEYSTROKE_STATE *pKeyState,
                     bool freshCompositionState = false);
    bool _IsKeyboardDisabled() const
    {
        return _client == nullptr;
    }
    bool _IsCompositionActiveForKeyGuard() const;
    bool _ApplyBackspaceHoldGuard(UINT vk, bool repeat);
    void _ApplyCapsLockKeyDownSideEffects(bool capsLockEnabled);
    void _NotePassthroughStatistics(UINT virtualKey, WCHAR wch, std::uint64_t messageTime);
    void _ApplyVimModeEscape(UINT key, bool repeat, bool eaten);
    KeyDownDispatchResult _DispatchKeyDown(UINT vk, bool repeat, WCHAR translatedWch, const UINT *modifiersDown,
                                           const _KEYSTROKE_STATE *prevalidatedKeyState, bool canDefer,
                                           std::uint64_t expectedFocusGeneration, std::uint64_t deferredReplayToken,
                                           BOOL *pIsEaten);
    void _DispatchPreservedKey(CompositionEngine::PreservedKey key, BOOL *pIsEaten, std::uint64_t expectedFocusGeneration,
                               bool isPrevalidated, std::uint64_t deferredReplayToken);

    // 热键（KeyEventSink_Hotkeys.cpp）
    void _TrackModifierHotkeyArming(UINT code, bool repeat, bool isKeyUp);
    bool _MatchChordInputHotkey(UINT code, CompositionEngine::PreservedKey *hotkey) const;
    bool _MatchModifierReleaseHotkey(UINT code, CompositionEngine::PreservedKey *hotkey);
    bool _QueueInputHotkey(CompositionEngine::PreservedKey hotkey, BOOL *pIsEaten);
    // 二三候选键里的左右 Shift / Ctrl（engine/contracts/candidate_select_keys.h）：沿用切换中英文的单按判定（中间
    // 没按过别的键、500 ms 内松开）；有输入时把这次松开排进延迟队列当选词键，并解除切换中英文的判定。
    // macOS：左右由 flagsChanged 的键码给出（KeyInput::rightSide），不看扫描码。
    bool _TryQueueCandidateSlotRelease(UINT code, bool right);
    static bool _CanQueueHotkeyBehindBarrier(CompositionEngine::PreservedKey hotkey);

    // 延迟队列（KeyEventSink_DeferredKeys.cpp）
    bool _HasDeferredKeyBarrier() const;
    bool _DeferredKeyQueueHasCapacity() const;
    void _EnsureDeferredKeyProjection();
    void _ApplyDeferredKeyProjection(const _KEYSTROKE_STATE &keyState, WCHAR wch, UINT code = 0);
    void _ApplyDeferredPreservedKeyProjection(CompositionEngine::PreservedKey key);
    bool _ClassifyDeferredKeyDown(UINT vk, bool repeat, WCHAR translatedWch, const UINT *modifiersDown,
                                  WCHAR *classifiedWch, UINT *classifiedCode, _KEYSTROKE_STATE *keyState);
    bool _QueueDeferredKeyDown(UINT vk, bool repeat, WCHAR translatedWch, UINT modifiersDown,
                               const _KEYSTROKE_STATE &keyState, bool scheduleDrain = true);
    bool _QueueDeferredPreservedKey(CompositionEngine::PreservedKey key);
    void _ClearDeferredKeyDowns();
    void _ArmEmptyDeferredProjection();
    void _ReleaseIdleDeferredProjection();
    void _CompleteDeferredKeyReplay(std::uint64_t replayToken);
    void _FailDeferredKey(std::uint64_t replayToken, DeferredKeyFailureReason reason);
    void _ScheduleDeferredKeyDownDrain();
    void _DrainOneDeferredKeyDown();

    // 等 server 处理完再应用的键（MetasequoiaIME_AsyncRequests.cpp / _WindowProc.cpp）
    void _AwaitKeyRequest(PendingKeyRequest request);
    void _RunPendingKeyRequest(PendingKeyRequest request);
    void _RunFinalizeCandidate(PendingKeyRequest &request);
    void _RunPunctuationCommit(PendingKeyRequest &request);
    void _RunServerCandidateKey(PendingKeyRequest &request);
    void _RunLanguageSwitchMode(PendingKeyRequest &request);
    void _ClearPendingKeyRequests();
    bool _KeyStateNeedsServerReply(const _KEYSTROKE_STATE &keyState, UINT code) const;

    // ---------------- 处理函数（KeyHandler.cpp / KeyStateCategory.cpp）----------------
    HRESULT _InvokeKeyHandler(UINT code, WCHAR wch, _KEYSTROKE_STATE keyState, std::uint64_t requestId,
                              std::wstring prefetchedText = {}, std::uint64_t deferredReplayToken = 0);
    HRESULT _KeyStateHandler(KEYSTROKE_CATEGORY category, KEYSTROKE_FUNCTION function, UINT code, WCHAR wch,
                             std::uint64_t requestId, const std::wstring &prefetchedText);
    void _DeleteCandidateList();
    HRESULT _HandleComplete();
    HRESULT _HandleCompleteCommitFirst();
    HRESULT _HandleCancel();
    HRESULT _HandleEscapeCancel(std::uint64_t requestId);
    void _ClearCreatingWordState();
    HRESULT _HandleToogleIMEMode();
    HRESULT _HandleInsertText(const std::wstring &text);
    HRESULT _HandleLanguageSwitchMode(UINT code, const std::wstring &payload);
    HRESULT _HandleCommitCandidateAndContinue(const std::wstring &payload);
    HRESULT _HandleUpdateVoiceComposition(const std::wstring &text);
    HRESULT _HandleCommitVoiceComposition(const std::wstring &text);
    HRESULT _HandleCancelVoiceComposition();
    HRESULT _HandleCompositionInput(WCHAR wch, std::uint64_t requestId);
    HRESULT _HandleCompositionInputWorker(std::uint64_t requestId, bool pageRestored = false);
    HRESULT _CreateAndStartCandidate();
    HRESULT _HandleCompositionFinalize(BOOL isCandidateList);
    HRESULT _HandleCompositionConvert(BOOL isWildcardSearch);
    HRESULT _ApplyCreatingWordPayload(const CreatingWordPayload &payload, bool pageRestored = false);
    HRESULT _HandleApplyCompositionRestore(const std::wstring &payload);
    HRESULT _HandleCompositionBackspace(std::uint64_t requestId);
    HRESULT _HandleCompositionBackspaceSegment(std::uint64_t requestId);
    HRESULT _HandleCompositionDelete(std::uint64_t requestId);
    HRESULT _HandleCompositionArrowKey(KEYSTROKE_FUNCTION keyFunction, std::uint64_t requestId);
    HRESULT _SetCompositionCaretSelection();
    HRESULT _HandleCompositionArrowKeySegment(KEYSTROKE_FUNCTION keyFunction, std::uint64_t requestId);
    HRESULT _HandleCompositionPunctuation(UINT code, WCHAR wch, std::uint64_t requestId,
                                          const std::wstring &prefetchedText);
    HRESULT _HandleCompositionDoubleSingleByte(WCHAR wch);
    HRESULT _HandleCandidateFinalize(std::uint64_t requestId, const std::wstring &prefetchedText);
    HRESULT _HandleCandidateFinalizeForVKReturn();
    HRESULT _HandleCandidateArrowKey(KEYSTROKE_FUNCTION keyFunction, std::uint64_t requestId);
    HRESULT _HandleDirectPunctuation(UINT code, WCHAR wch, std::uint64_t requestId, const std::wstring &prefetchedText);
    HRESULT _HandleDeferredApplicationText(WCHAR wch);
    HRESULT _HandleSmartPunctuation(WCHAR wch, KEYSTROKE_FUNCTION function);
    std::wstring _ApplyCharacterWidthForCommit(const std::wstring &text) const;

    // ---------------- 组合（Composition.cpp / EndComposition.cpp / StartComposition.cpp）----------------
    void _StartComposition();
    HRESULT _AddComposingAndChar(const std::wstring &text, bool voicePreview = false);
    HRESULT _AddCharAndFinalize(const std::wstring &text);
    HRESULT _InsertTextToComposition(const std::wstring &text);
    HRESULT _SetCompositionTextAndSelection(const std::wstring &text);
    HRESULT _CommitMultilineCandidate(const std::wstring &text);
    void _RemoveDummyCompositionForComposing();
    // hostEnded：宿主或焦点离开替用户结束了组合（参考实现 OnCompositionTerminated / EndComposition 的
    // discardPreview），不补中英文间的空格。
    void _TerminateComposition(bool hostEnded = false);
    // 离开输入（deactivateServer、commitComposition、切走输入法）时结束组合：开了「离开时清除未选词的拼音」且
    // 组合里是拼音时删掉它，否则拼音留在文档里。
    void _EndCompositionOnBlur();
    void _FlushMarkedText();

    // 中英文间加空格（Composition.cpp）。规则在 engine/contracts/chinese_ascii_spacing.h；Server 只管同一次
    // 上屏内部，上屏文字与文档前后文字的交界在这里补。
    bool _IsChineseAsciiSpacingActive() const;
    FanyImeChineseAsciiSpacing::Neighbor _ReadChineseAsciiSpacingNeighbor(bool before);
    // 要写在光标（或组合）位置的 text 首尾各补不补空格，左边读不到时用 _chineseAsciiSpacingMemory。
    FanyImeChineseAsciiSpacing::Padding _DecideChineseAsciiSpacing(std::wstring_view text);
    std::wstring _ApplyChineseAsciiSpacing(const std::wstring &text);
    void _RememberChineseAsciiSpacingText(std::wstring_view written);
    void _ForgetChineseAsciiSpacingMemory();
    // 每个按键（含交还宿主的）都经过这里，维护上面的后备记录。
    void _NoteKeyForChineseAsciiSpacing(UINT code, WCHAR wch, bool isEaten);

    // 候选窗会话（CandidateListUIPresenter 的 Begin/Update/Move/EndCandidateUiSession）
    void _NotifyCandidateUI();
    void _EndCandidateUiSession();
    void _MoveCandidateUiSession();
    void _RefreshCaretPoint();

    // 智能标点 / 成对标点（Composition.cpp）
    WCHAR _GetPrecedingDocumentChar();
    int _GetPrecedingDocumentChars(WCHAR *buffer, int count);
    WCHAR _GetFollowingDocumentChar();
    WCHAR _GetPrecedingCharForSmartPunctuation();
    bool _SmartPunctuationFingerprintMatches(WCHAR beforeChar);
    static WCHAR _GetPairedPunctuationClosingFor(WCHAR opening);
    void _PushPairedPunctuation(WCHAR opening, WCHAR closing, bool requiresReadback = false);
    // 组合里只有一个日语括号键、括号候选开着，且成对标点对这个宿主生效。
    bool _IsPairedJapaneseBracketComposition();
    // 用 text（选定的括号加上跟它一起上屏的内容）替换那个组合，逐个补全或跨过成对的另一半。后面还要写字，
    // 光标必须当场到位：宿主不支持当场移动光标时，照原样写这个括号，不补另一半。
    HRESULT _CommitBracketTextWithPairs(const std::wstring &text, bool compositionFollows);
    bool _TryOpenPairInPlace(WCHAR opening, WCHAR closing);
    void _ClearPairedPunctuationStack();
    bool _TryStepOverPairedPunctuation(WCHAR closing);
    void _NoteKeyForPairedPunctuation(UINT code);
    bool _QueuePairedPunctuationCaretMove(int delta);
    void _ClearSmartPunctuationAction();
    bool _RewritePrecedingCharInPlace(WCHAR expected, WCHAR replacement);
    bool _CanInterceptSmartPunctuationConvert();
    bool _CanInterceptSmartPunctuationRevert(WCHAR wch);
    void _WriteDirectSmartPunctuationState(WCHAR triggerKey, WCHAR chinese, WCHAR ascii, WCHAR beforeChar);
    void _NoteCommittedChinesePunctuation(const std::wstring &committedText, bool autoClosedPair, WCHAR beforeChar);
    void _InvalidateSmartPunctuationShadow();
    void _UpdateSmartPunctuationShadow(UINT code, WCHAR wch, bool isEaten);
    void _NoteKeyForSmartPunctuation(UINT code, WCHAR wch, bool isEaten, KEYSTROKE_FUNCTION function);
    std::wstring _ResolveSmartPunctuation(WCHAR wch, WCHAR precedingChar);
    HRESULT _ExecuteSmartPunctuationAction(WCHAR wch, KEYSTROKE_FUNCTION function);
    std::string _ForegroundIdentity() const;

    // worker 帧
    void _ApplyWorkerCompartmentSwitch(std::uint32_t messageType);
    void _AssembleVoiceCompositionFrame(std::uint32_t msgType, const std::wstring &payload);
    void _ResetVoiceCompositionAssemble();
    void _DispatchUnsolicitedText(KEYSTROKE_FUNCTION function, const std::wstring &text);
    void _HandleVoiceInsertText(const std::wstring &payload);

    // ---------------- 成员 ----------------
    TextClient *_client = nullptr;
    ZhuyinInput _zhuyin;
    StatusObserver _statusObserver;
    CompositionEngine _engine;
    TipBoundState _bound;
    // 处理本服务的回调期间把 tip_session.h 的查询绑到自己身上。
    struct BindScope
    {
        explicit BindScope(TextService *service) : previous(&TipBound())
        {
            TipBind(&service->_bound);
        }
        ~BindScope()
        {
            TipBind(previous);
        }
        const TipBoundState *previous;
    };

    // 传输
    std::shared_ptr<Connection> _connection;
    std::uint64_t _clientId = 0;
    std::uint64_t _helloRequestId = 0;
    std::uint64_t _nextRequestId = 0;
    std::map<std::uint64_t, ServerReply> _pendingReplies;
    std::deque<ServerReply> _unsolicitedReplies;
    bool _activationRequired = false;
    bool _focusResetPending = false;
    bool _activated = false;
    std::uint64_t _expectedWorkerFocusToken = 0;
    std::uint64_t _acknowledgedWorkerFocusToken = 0;
    bool _workerCommitReady = false;
    bool _localSessionResetPending = false;

    // 组合
    bool _composing = false;
    std::wstring _compositionText;
    size_t _markedCaret = 0;
    // 日语预编辑里已选定的那段（显示成另一种下划线），没有时长度为 0。
    japanese::PreeditRange _markedConfirmed;
    bool _markedTextDirty = false;
    std::uint64_t _compositionEpoch = 1;
    bool _voiceCompositionActive = false;
    // 组合里显示的是可丢弃的拼音（参考实现 InlinePreview::Spelling）：「离开时清除未选词的拼音」开着、且没有已选的
    // 造词前缀时由组字路径置上，其余写组合的路径清掉。
    bool _spellingPreview = false;
    std::wstring _wordForCreatingWord;
    std::wstring _pendingCreateWordPreedit;
    std::wstring _toggleImeFallbackBuffer;

    // 候选（CCandidateListUIPresenter 的本地镜像：server 画候选窗，前端只管会话的开始 / 移动 / 结束）
    bool _candidatePresenter = false;
    bool _candidateUiSessionActive = false;
    CANDIDATE_MODE _candidateMode = CANDIDATE_NONE;
    BOOL _isCandidateWithWildcard = FALSE;
    int _caretPoint[2] = {0, kInvalidCaretY};
    bool _hasSentCaretPoint = false;
    int _sentCaretPoint[2] = {0, 0};

    // 延迟队列
    std::deque<DeferredKeyDown> _deferredKeyDowns;
    bool _hasDeferredKeyInFlight = false;
    DeferredKeyDown _deferredKeyInFlight;
    std::uint64_t _deferredKeyReplayToken = 0;
    std::uint64_t _nextDeferredKeyReplayToken = 0;
    std::uint64_t _deferredKeyFocusGeneration = 1;
    bool _deferredKeyDrainPosted = false;
    bool _pagingHelpcodeHint = false;
    // macOS：正在分类的这一键的 Set 1 扫描码（KeyInput::scanCode），JIS 假名直输按它取假名；参考实现读 lParam。
    unsigned _keyScanCode = 0;
    bool _deferredKeyProjectionValid = false;
    bool _deferredProjectedImeOpen = false;
    bool _deferredProjectedJapaneseMode = false;
    FanyImeTemporaryJapanese::Policy _deferredProjectedTemporaryJapanesePolicy = 0;
    bool _deferredProjectedPunctuationOpen = false;
    bool _deferredProjectedDoubleSingleByteOpen = false;
    size_t _deferredProjectedInputLength = 0;
    std::wstring _deferredProjectedRawInput;
    size_t _deferredProjectedCaret = 0;
    bool _deferredProjectedCandidateActive = false;
    bool _serverUnavailableFallbackActive = false;

    // 等待中的键
    std::map<std::uint64_t, PendingKeyRequest> _pendingKeyRequests; // request id → 请求
    std::uint64_t _pendingTimerGeneration = 0;

    // 热键
    bool _shiftHotkeyArmed = false;
    bool _shiftHeld = false;
    bool _ctrlHeld = false;
    bool _modifierUsedInChord = false; // 按住的 Shift / Ctrl 已经和字符键一起用过
    std::chrono::steady_clock::time_point _modifierReleasedAt{};
    bool _ctrlHotkeyArmed = false;
    std::chrono::steady_clock::time_point _modifierHotkeyExpire{};
    bool _backspaceHoldArmed = false;
    bool _capsLockKnown = false;
    bool _capsLockState = false;

    // 统计去重
    UINT _passthroughStatsVirtualKey = 0;
    std::uint64_t _passthroughStatsMessageTime = 0;

    // 智能标点 / 成对标点
    SmartPunctuationAction _smartPunctuationAction;
    // 中英文间加空格的后备记录：宿主读不出文档时，用最近一次写进文档的字符判断左边（参考实现
    // ChineseAsciiSpacingMemory）。lastUnit 是上屏文字的最后一个字符，透传的按键记 0。
    struct ChineseAsciiSpacingMemory
    {
        FanyImeChineseAsciiSpacing::CharClass lastClass = FanyImeChineseAsciiSpacing::CharClass::Other;
        WCHAR lastUnit = 0;
        bool valid = false;
        std::uint64_t focusToken = 0;
    };
    ChineseAsciiSpacingMemory _chineseAsciiSpacingMemory;
    WCHAR _smartPunctuationShadowChar = 0;
    bool _smartPunctuationShadowValid = false;
    std::vector<PairedPunctuationEntry> _pairedPunctuationStack;

    // 语音组字分帧
    std::wstring _voiceCompositionAssemble;
    std::uint32_t _voiceCompositionAssembleMsg = 0;
    std::uint64_t _voiceCompositionAssembleGeneration = 0;
    bool _voiceCompositionAssembleActive = false;

    // 生命周期守卫：异步任务捕获它，TextService 销毁后不再回调。
    std::shared_ptr<bool> _alive = std::make_shared<bool>(true);
};
