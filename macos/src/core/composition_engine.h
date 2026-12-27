#pragma once

// 参考实现 windows/src/Composition/CompositionProcessorEngine*.cpp（CCompositionProcessorEngine）的移植：
// 按键缓冲与光标、按键分类（IsVirtualKeyNeed*）、标点表与智能标点映射、全角、输入状态与 preserved key。
//
// TSF 的 compartment（GUID_COMPARTMENT_KEYBOARD_OPENCLOSE、标点、全半角）在 macOS 上没有对应物，换成
// 本类里的三个布尔量；参考实现里 compartment 变化的回调（CompartmentCallback：更新标点、发状态快照、
// 刷新语言栏）改成 Host::OnCompartmentChanged。语言栏按钮换成 IMK 菜单，由 Host 刷新。

#include <Windows.h>

#include <cstddef>
#include <string>
#include <vector>

#include "tip_defs.h"
#include "engine/contracts/temporary_japanese_input.h"

class CompositionEngine
{
  public:
    enum class PreservedKey
    {
        None,
        ImeMode,          // bare Shift（按下后松开）
        ImeMode02,        // Ctrl+Alt+Space
        ImeMode03,        // bare Ctrl
        EnglishInputMode, // Ctrl+Shift+E（保留表项，实际走 InputStateShortcuts）
        DoubleSingleByte, // 全角/半角（默认 Ctrl+Shift+Space）
        Punctuation,      // 中英文标点（默认 Ctrl+.）
    };

    enum class PreservedKeyAction
    {
        None,
        ToggleImeMode,
        ToggleDoubleSingleByteMode,
        TogglePunctuationMode
    };

    enum class Compartment
    {
        KeyboardOpen,
        Punctuation,
        DoubleSingleByte,
    };

    // 引擎需要的宿主能力（参考实现里由 CMetasequoiaIME 与 TSF compartment 提供）。
    class Host
    {
      public:
        virtual ~Host() = default;
        virtual bool HostIsComposing() const = 0;
        virtual void HostClearPairedPunctuationStack() = 0;
        // compartment 值变了（参考实现 CompartmentCallback 的入口）。
        virtual void OnCompartmentChanged(Compartment compartment, bool externalWrite) = 0;
        // 用户操作触发的光标旁状态提示（SendCaretStateSwitchEvent）。
        virtual void SendCaretStateSwitchEvent(UINT eventType, bool enabled, UINT trigger, bool capsLockEnabled) = 0;
        virtual FanyImeTemporaryJapanese::Policy TemporaryJapanesePolicy() const = 0;
        // Shift 切换语言时把 VK_SHIFT 当按键发给 server（参考实现 OnPreservedKey 里的 SendKeyEventToUIProcess）。
        virtual void NotifyServerImeToggleKey() = 0;
        // 用户改了全半角，server 要记住当前语言的宽度（参考实现 WM_NotifyFullwidthPreference）。
        virtual void NotifyFullwidthPreference(bool fullwidth, bool japanese) = 0;
    };

    explicit CompositionEngine(Host *host);

    // ---- 按键分类（CompositionProcessorEngine_KeyClassify.cpp）----
    BOOL IsVirtualKeyNeed(UINT uCode, WCHAR *pwch, BOOL fComposing, CANDIDATE_MODE candidateMode,
                          BOOL hasCandidateWithWildcard, UINT modifiers, _KEYSTROKE_STATE *pKeyState);
    BOOL IsVirtualKeyNeedForFreshComposition(UINT uCode, WCHAR *pwch, _KEYSTROKE_STATE *pKeyState);

    static bool IsMidSentenceHelpcodeTriggerKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length,
                                                size_t caret);
    static bool IsDirectHelpcodeInputKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length, size_t caret);
    static bool IsDirectHelpcodeEndTriggerRewriteKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length,
                                                     size_t caret);
    static bool IsDateTimeInputKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length, size_t caret);
    static bool IsVModeInputKey(WCHAR wch, const WCHAR *buffer, size_t length, size_t caret);
    static bool IsVModeComposition(const WCHAR *buffer, size_t length);
    static bool IsVModeSelectionLetterKey(UINT uCode, const WCHAR *buffer, size_t length);
    static WCHAR NormalizeMidSentenceHelpcodeTrigger(WCHAR wch, const WCHAR *buffer, size_t length, size_t caret);
    WCHAR NormalizeMidSentenceHelpcodeTrigger(WCHAR wch) const
    {
        return NormalizeMidSentenceHelpcodeTrigger(wch, _keystrokeBuffer.data(), _keystrokeBuffer.size(),
                                                   _caretPosition);
    }

    // ---- 按键缓冲（CompositionProcessorEngine.cpp）----
    BOOL AddVirtualKey(WCHAR wch);
    void RemoveVirtualKey(size_t dwIndex);
    BOOL RemoveVirtualKeyBeforeCaret();
    BOOL RemoveVirtualKeyAtCaret();
    void PurgeVirtualKey();
    BOOL MoveCaret(int offset);
    void MoveCaretToEdge(bool toEnd);
    size_t GetCaretPosition() const
    {
        return _caretPosition;
    }
    void SetRenderedPreedit(std::wstring preedit, size_t prefixLength, std::vector<size_t> caretMap = {});
    size_t GetRenderedCaretPosition() const;
    size_t GetVirtualKeyLength() const
    {
        return _keystrokeBuffer.size();
    }
    const std::wstring &GetKeystrokeBuffer() const
    {
        return _keystrokeBuffer;
    }
    // GetReadingStrings：按键缓冲本身（只有一项），以及其中是否带通配符。
    bool GetReadingString(std::wstring &reading, BOOL *pIsWildcardIncluded);

    // ---- preserved key（CompositionProcessorEngine_PreservedKeys.cpp）----
    BOOL IsPreservedKeyEligible(PreservedKey key);
    PreservedKeyAction GetPreservedKeyAction(PreservedKey key) const;
    void OnPreservedKey(PreservedKey key, BOOL *pIsEaten, BOOL *pNeedToggleIMEMode, BOOL isPrevalidated = FALSE,
                        BOOL notifyServer = TRUE);

    // ---- 输入状态（CompositionProcessorEngine_Modes.cpp）----
    void ToggleIMEMode();
    void SetIMEMode(BOOL bOpen);
    HRESULT SetIMEModeForLanguageSwitch(BOOL bOpen);
    // 「全半角跟随语言」开着时，恢复当前语言记住的宽度（英文总是半角）；关着什么都不做。
    void SyncCharacterWidthWithImeMode(BOOL isOpen);
    BOOL GetIMEMode() const
    {
        return _keyboardOpen;
    }
    void ApplyPendingImeModeAfterCompositionCommit();
    void ApplyPunctuationLock(int lock);
    void SetPunctuationMode(BOOL bOpen);
    void SyncPunctuationWithCapsLock(bool capsLockEnabled);
    BOOL GetPunctuationMode() const
    {
        return _punctuationOpen;
    }
    void SetDoubleSingleByteMode(BOOL bOpen);
    BOOL GetDoubleSingleByteMode() const
    {
        return _doubleSingleByteOpen;
    }
    // 激活（ActivateEx）时按 input.default_ime_mode 设置初始状态。
    void InitializeCompartments();
    // 外部写入（菜单、工具栏）：参考实现里语言栏点击直接写 OPENCLOSE，CompartmentCallback 当作外部写入处理。
    void SetKeyboardOpenFromExternal(BOOL isOpen);
    void SendCaretStateSwitchEvent(UINT eventType, bool enabled, UINT trigger = 0, bool capsLockEnabled = false);

    // ---- 标点 ----
    BOOL IsPunctuation(WCHAR wch);
    const WCHAR *GetPunctuation(WCHAR wch);
    static BOOL IsSmartAsciiPunctuationKey(WCHAR wch);
    std::wstring ResolvePunctuation(WCHAR wch, WCHAR precedingChar);
    static bool IsSmartPunctuationChinese(WCHAR ch);
    static WCHAR GetSmartPunctuationAscii(WCHAR chinese);
    void BalanceNestPairAfterAutoClose(WCHAR openingCode);
    BOOL IsDoubleSingleByte(WCHAR wch);

    BOOL IsWildcard() const
    {
        return _isWildcard;
    }
    BOOL IsDisableWildcardAtFirst() const
    {
        return _isDisableWildcardAtFirst;
    }
    static BOOL IsWildcardChar(WCHAR wch)
    {
        return (wch == L'?' || wch == L'*') ? TRUE : FALSE;
    }

    // 候选序号键（CCandidateRange）：'1'..'9' 与小键盘 1..8。
    static BOOL IsCandidateIndexKey(UINT vKey);
    static int CandidateIndexForKey(UINT vKey)
    {
        (void)vKey;
        return 0; // 参考实现 CCandidateRange::GetIndex：总是 0（真正的序号由 server 解析）。
    }

  private:
    struct PunctuationPair
    {
        WCHAR code;
        std::wstring punctuation;
        std::wstring pair;
        bool isPairToggle = false;
    };
    struct PunctuationNestPair
    {
        WCHAR codeBegin;
        std::wstring punctuationBegin;
        std::wstring pairBegin;
        WCHAR codeEnd;
        std::wstring punctuationEnd;
        std::wstring pairEnd;
        int nestCount = 0;
    };

    BOOL IsVirtualKeyKeystrokeComposition(UINT uCode, _KEYSTROKE_STATE *pKeyState, KEYSTROKE_FUNCTION function);
    BOOL IsKeystrokeRange(UINT uCode, _KEYSTROKE_STATE *pKeyState, CANDIDATE_MODE candidateMode);
    BOOL CheckShiftKeyOnly(PreservedKey key) const;
    HRESULT SetKeyboardOpenCompartment(BOOL isOpen);
    void SyncPunctuationWithImeMode(BOOL isOpen);
    void ReleaseConfiguredImeModeDefense()
    {
        _defendConfiguredImeMode = FALSE;
    }

    Host *_host;
    std::wstring _keystrokeBuffer;
    size_t _caretPosition = 0;
    std::wstring _renderedPreedit;
    size_t _renderedPreeditPrefixLength = 0;
    std::vector<size_t> _renderedPreeditCaretMap;
    BOOL _hasWildcardIncludedInKeystrokeBuffer = FALSE;

    std::vector<PunctuationPair> _punctuationPairs;
    std::vector<PunctuationNestPair> _punctuationNestPairs;

    // compartment
    BOOL _keyboardOpen = FALSE;
    BOOL _punctuationOpen = FALSE;
    BOOL _doubleSingleByteOpen = FALSE;
    bool _capsLockPunctuationKnown = false;
    bool _capsLockPunctuationApplied = false;
    int _appliedPunctuationLock = 0; // Global::PunctuationLock::Follow
    BOOL _defendConfiguredImeMode = FALSE;
    bool _suppressWidthPreferenceLearning = false;
    BOOL _hasPendingImeModeAfterCompositionCommit = FALSE;
    BOOL _pendingImeModeAfterCompositionCommit = FALSE;

    BOOL _isWildcard = TRUE;
    BOOL _isDisableWildcardAtFirst = TRUE;
};
