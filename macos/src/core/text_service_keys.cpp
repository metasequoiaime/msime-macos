// TextService：按键入口、热键、延迟队列与「等 server 处理完再应用」的键。
// 对应参考实现 Key/KeyEventSink.cpp、Key/KeyEventSink_Hotkeys.cpp、Key/KeyEventSink_DeferredKeys.cpp，以及
// IME/MetasequoiaIME_WindowProc.cpp 的 WM_Async* 分支、IME/MetasequoiaIME_AsyncRequests.cpp 的请求表。
//
// macOS 的改动：
//   * TSF 的 OnTestKeyDown + OnKeyDown 是同一个 IMK handleEvent（返回值就是 *pIsEaten），合成 _OnKeyDown。
//   * Shift / Ctrl 单按的切换来自 NSEventTypeFlagsChanged（_OnModifier），对应 OnTestKeyUp 的 bare-Shift 分支；
//     参考实现给 mintty 装的键盘钩子在 macOS 上不需要。
//   * WM_Async* 的「轮询上屏回复」改成等 OnRequestSettled（见 text_service.h 文件头）。

#include "text_service.h"
#include "engine/contracts/candidate_digit_key.h"

#include <cwctype>

#include "stats_collector.h"
#include "tip_config.h"
#include "tip_globals.h"
#include "tip_log.h"
#include "engine/contracts/candidate_select_keys.h"
#include "engine/contracts/ipc_negotiation.h"
#include "engine/contracts/key_chord.h"
#include "engine/contracts/mid_sentence_helpcode.h"
#include "engine/contracts/paging_helpcode.h"
#include "engine/contracts/multilingual_input.h"
#include "ipc/inproc_transport.h"
#include "platform/mac/main_thread.h"
#include "secure_input.h"
#include "config/ime_config.h"

namespace
{
// Room for a fast burst typed while a slow edit session or a focus session
// activation holds the FIFO. A key that does not fit is not eaten.
constexpr size_t MAX_DEFERRED_KEY_DOWN_COUNT = static_cast<size_t>(MAX_PINYIN_LENGTH) * 2 + 32;
constexpr auto kModifierHotkeyToggleLimit = std::chrono::milliseconds(500);
// OnRequestSettled 理应总会到达；这只是兜底（server 卡死）——与参考实现的上屏窗口相同。
constexpr double kSettlementFallbackMs = 1500;

constexpr HRESULT kHrCommitReplyAmbiguous = static_cast<HRESULT>(0x8004A001u);
constexpr HRESULT kHrTransportBroken = static_cast<HRESULT>(0x8007006Du); // HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE)
constexpr HRESULT kHrProjectionInvalidated = static_cast<HRESULT>(0x0004A002);

bool IsShiftVk(UINT code)
{
    return code == VK_SHIFT || code == VK_LSHIFT || code == VK_RSHIFT;
}

bool IsControlVk(UINT code)
{
    return code == VK_CONTROL || code == VK_LCONTROL || code == VK_RCONTROL;
}

bool IsAltVk(UINT code)
{
    return code == VK_MENU || code == VK_LMENU || code == VK_RMENU;
}

bool IsWinVk(UINT code)
{
    return code == VK_LWIN || code == VK_RWIN;
}

bool IsBareModifierKey(UINT code)
{
    return IsShiftVk(code) || IsControlVk(code) || IsAltVk(code) || IsWinVk(code);
}

bool IsOnlyModifierPhysicallyDown(UINT keptDownVk)
{
    const KeyModifiers &m = KeyboardState::Current().Modifiers();
    const bool shift = m.shift, ctrl = m.ctrl, alt = m.alt, win = m.win;
    if (keptDownVk == VK_SHIFT)
        return shift && !ctrl && !alt && !win;
    if (keptDownVk == VK_CONTROL)
        return ctrl && !shift && !alt && !win;
    return false;
}

// ---- key_event_sink_detail ----
KEYSTROKE_FUNCTION SegmentEditFunction(UINT code, UINT modifiers)
{
    if ((modifiers & 0b00000111u) != 0b00000010u || IsWinKeyDown())
    {
        return FUNCTION_NONE;
    }
    switch (code)
    {
    case VK_BACK:
        return FUNCTION_BACKSPACE_SEGMENT;
    case VK_LEFT:
        return FUNCTION_MOVE_LEFT_SEGMENT;
    case VK_RIGHT:
        return FUNCTION_MOVE_RIGHT_SEGMENT;
    default:
        return FUNCTION_NONE;
    }
}

bool IsLegacyEnglishInputModeToggle(UINT code, UINT modifiers)
{
    return code == 'E' && (modifiers & 0b00000111u) == 0b00000011u;
}

bool IsEnglishInputModeToggle(UINT code, UINT modifiers)
{
    if ((modifiers & FanyImeKeyChord::Control) == 0)
        return false;
    if (!SupportsInputStateShortcuts())
        return IsLegacyEnglishInputModeToggle(code, modifiers);
    if (IsWinKeyDown())
        modifiers |= FanyImeKeyChord::Win;
    return FanyUtils::ReadConfiguredSwitchLanguageHotkeys().input_state.Match(code, modifiers) ==
           FanyImeInputStateShortcuts::Action::EnglishCandidates;
}

bool IsTranslationCommitShortcut(UINT code, UINT modifiers)
{
    return code == VK_RETURN && (modifiers & 0b00000111u) == 0b00000010u && !IsWinKeyDown() &&
           FanyUtils::ReadConfiguredCandidateTranslationsEnabled();
}

bool IsTranslationDigitShortcut(UINT code, UINT modifiers)
{
    const bool digit = (code >= L'1' && code <= L'9') || (code >= VK_NUMPAD1 && code <= VK_NUMPAD9);
    return digit && (modifiers & 0b00000111u) == 0b00000010u && !IsWinKeyDown() &&
           FanyUtils::ReadConfiguredCandidateTranslationsEnabled();
}

bool IsDrDictLookupShortcut(UINT code, UINT modifiers)
{
    if (code != VK_RETURN || IsWinKeyDown())
        return false;
    const unsigned mods = modifiers & 0b00000111u;
    if (mods == 0b00000011u)
        return FanyUtils::ReadConfiguredDrDictLookupCandidateHotkey();
    if (mods == 0b00000110u)
        return FanyUtils::ReadConfiguredDrDictLookupPreeditHotkey();
    return false;
}

bool IsPinyinCommitShortcut(UINT code, UINT modifiers)
{
    return ShouldCommitPinyinOnShiftEnter(FanyUtils::ReadConfiguredSwitchLanguageHotkeys().commit_pinyin_shift_enter,
                                          code, modifiers, IsWinKeyDown());
}

bool IsJapaneseModeToggle(UINT code, UINT modifiers)
{
    return FanyImeProtocol::IsJapaneseModeShortcut(code, modifiers) && SupportsJapaneseModeShortcut() &&
           !IsWinKeyDown() && FanyUtils::ReadConfiguredSwitchLanguageHotkeys().japanese_ctrl_shift_r;
}

bool IsCharacterSetInputModeToggle(UINT code, UINT modifiers)
{
    return FanyImeProtocol::IsCharacterSetShortcut(code, modifiers) && !IsWinKeyDown() &&
           SupportsCharacterSetShortcut() && FanyUtils::ReadConfiguredSwitchLanguageHotkeys().character_set_ctrl_shift_f;
}

bool UsesLanguageSwitchTargetRequest()
{
    return SupportsLanguageSwitchTarget() && !IsWinKeyDown() &&
           GetEffectiveLanguageSwitchTarget() != FanyImeMultilingualInput::Target::Follow;
}

void ClearReleasedShiftModifierState()
{
    if (KeyboardState::Current().Modifiers().shift)
    {
        return;
    }
    Global::IsShiftKeyDownOnly = FALSE;
    Global::PureShiftKeyDown = FALSE;
    Global::PureShiftKeyUp = FALSE;
    Global::ModifiersValue &= ~(TF_MOD_SHIFT | TF_MOD_LSHIFT | TF_MOD_RSHIFT);
}

struct DeferredShadowState
{
    bool imeOpen = false;
    bool japaneseMode = false;
    FanyImeTemporaryJapanese::Policy temporaryJapanesePolicy = 0;
    bool punctuationOpen = false;
    bool doubleSingleByteOpen = false;
    size_t inputLength = 0;
    std::wstring rawInput;
    size_t caret = 0;
    bool candidateActive = false;
    bool projectionValid = true;
};

void ApplyDeferredKeyState(DeferredShadowState &shadow, const _KEYSTROKE_STATE &keyState, WCHAR wch = 0, UINT code = 0)
{
    const auto clearComposition = [&shadow]() {
        shadow.inputLength = 0;
        shadow.rawInput.clear();
        shadow.caret = 0;
        shadow.candidateActive = false;
    };

    switch (keyState.Function)
    {
    case FUNCTION_ROMAJI_UNIT_EDIT:
    case FUNCTION_JIS_KANA: {
        static_assert(japanese::JapaneseRawCapacity == MAX_PINYIN_LENGTH);
        if (japanese::JisMark(wch) || code == VK_RETURN)
        {
            clearComposition();
            break;
        }
        const size_t marker = shadow.japaneseMode ? 0 : 1;
        if (shadow.rawInput.size() < marker)
        {
            shadow.projectionValid = false;
            break;
        }
        std::string body(shadow.rawInput.begin() + marker, shadow.rawInput.end());
        size_t caret = shadow.caret > marker ? shadow.caret - marker : 0;
        if (keyState.Function == FUNCTION_ROMAJI_UNIT_EDIT)
            japanese::EditRomajiUnits(body, caret, code, wch, japanese::JapaneseRawCapacity - marker);
        else if (japanese::EditJisKana(body, caret, code, wch))
        {
            clearComposition();
            break;
        }
        if (body.size() + marker <= MAX_PINYIN_LENGTH)
        {
            shadow.rawInput.resize(marker);
            shadow.rawInput.append(body.begin(), body.end());
            shadow.inputLength = shadow.rawInput.size();
            shadow.caret = marker + caret;
            shadow.candidateActive = !body.empty();
        }
        break;
    }
    case FUNCTION_INPUT:
        shadow.caret =
            FanyImeTemporaryJapanese::ClampCaret(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                 shadow.rawInput.data(), shadow.rawInput.size(), shadow.caret);
        wch = CompositionEngine::NormalizeMidSentenceHelpcodeTrigger(wch, shadow.rawInput.data(),
                                                                     shadow.rawInput.size(), shadow.caret);
        if (shadow.rawInput.size() < MAX_PINYIN_LENGTH && wch != L'\0')
        {
            const bool duplicateSeparator =
                wch == L'\'' && ((shadow.caret > 0 && shadow.rawInput[shadow.caret - 1] == L'\'') ||
                                 (shadow.caret < shadow.rawInput.size() && shadow.rawInput[shadow.caret] == L'\''));
            if (!duplicateSeparator)
            {
                shadow.rawInput.insert(shadow.caret, 1, wch);
                ++shadow.caret;
            }
        }
        shadow.inputLength = shadow.rawInput.size();
        shadow.candidateActive = false;
        break;
    case FUNCTION_FINALIZE_TEXTSTORE_AND_INPUT:
    case FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT:
        shadow.rawInput.assign(wch == L'\0' ? 0 : 1, wch);
        shadow.caret = shadow.rawInput.size();
        shadow.inputLength = shadow.rawInput.size();
        shadow.candidateActive = false;
        break;
    case FUNCTION_BACKSPACE: {
        shadow.caret = (std::min)(shadow.caret, shadow.rawInput.size());
        if (FanyImeTemporaryJapanese::CanBackspace(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                   shadow.rawInput.data(), shadow.rawInput.size(), shadow.caret))
        {
            shadow.rawInput.erase(shadow.caret - 1, 1);
            --shadow.caret;
        }
        shadow.inputLength = shadow.rawInput.size();
        if (shadow.inputLength == 0)
        {
            shadow.candidateActive = false;
        }
        break;
    }
    case FUNCTION_BACKSPACE_SEGMENT:
    case FUNCTION_MOVE_LEFT_SEGMENT:
    case FUNCTION_MOVE_RIGHT_SEGMENT:
    case FUNCTION_MOVE_LEFT_CANDIDATE:
    case FUNCTION_MOVE_RIGHT_CANDIDATE:
    case FUNCTION_SERVER_COMPOSITION_REWRITE:
        shadow.projectionValid = false;
        break;
    case FUNCTION_CONVERT_WILDCARD:
        shadow.candidateActive = shadow.inputLength > 0;
        break;
    case FUNCTION_CONVERT:
        clearComposition();
        break;
    case FUNCTION_LANGUAGE_SWITCH_MODE: {
        shadow.temporaryJapanesePolicy = FanyImeTemporaryJapanese::LeaveEnglish(shadow.temporaryJapanesePolicy);
        const auto destination = code == 'R' ? (shadow.japaneseMode ? FanyImeMultilingualInput::Mode::Chinese
                                                                    : FanyImeMultilingualInput::Mode::Japanese)
                                             : FanyImeMultilingualInput::DestinationForTarget(
                                                   shadow.imeOpen, shadow.japaneseMode,
                                                   GetEffectiveLanguageSwitchTarget(), false);
        const bool wasImeOpen = shadow.imeOpen;
        shadow.imeOpen = destination != FanyImeMultilingualInput::Mode::English;
        if (shadow.imeOpen)
        {
            shadow.japaneseMode = destination == FanyImeMultilingualInput::Mode::Japanese;
        }
        if (shadow.imeOpen != wasImeOpen)
        {
            shadow.punctuationOpen = Global::ResolveFollowedPunctuationOpen(shadow.imeOpen) != FALSE;
        }
        clearComposition();
        break;
    }
    case FUNCTION_TOGGLE_ENGLISH_CANDIDATES:
        shadow.temporaryJapanesePolicy = FanyImeTemporaryJapanese::ToggleEnglish(shadow.temporaryJapanesePolicy);
        clearComposition();
        break;
    case FUNCTION_CANCEL:
        clearComposition();
        break;
    case FUNCTION_MOVE_LEFT:
        if (FanyImeTemporaryJapanese::CanMoveCaret(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                   shadow.rawInput.data(), shadow.rawInput.size(),
                                                   static_cast<std::int64_t>(shadow.caret) - 1))
        {
            --shadow.caret;
        }
        break;
    case FUNCTION_DELETE:
        shadow.caret = (std::min)(shadow.caret, shadow.rawInput.size());
        if (shadow.caret < shadow.rawInput.size())
        {
            shadow.rawInput.erase(shadow.caret, 1);
        }
        shadow.inputLength = shadow.rawInput.size();
        if (shadow.inputLength == 0)
        {
            shadow.candidateActive = false;
        }
        break;
    case FUNCTION_MOVE_RIGHT:
        if (shadow.caret < shadow.rawInput.size())
        {
            ++shadow.caret;
        }
        break;
    case FUNCTION_MOVE_HOME:
        shadow.caret = FanyImeTemporaryJapanese::MinimumCaret(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                              shadow.rawInput.data(), shadow.rawInput.size());
        break;
    case FUNCTION_MOVE_END:
        shadow.caret = shadow.rawInput.size();
        break;
    case FUNCTION_SERVER_CANDIDATE_KEY:
        // F6–F9 与日语的标点选词都会把当前组合上屏。
        if (FanyImeTemporaryJapanese::IsScriptKey(code) ||
            (SupportsJapaneseCandidateKeys() &&
             FanyImeTemporaryJapanese::IsMode(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                              shadow.rawInput.data(), shadow.rawInput.size()) &&
             FanyImeTemporaryJapanese::CandidatePunctuation(code, wch) &&
             !(code == VK_OEM_PLUS && (wch == L'=' || wch == L'+'))))
        {
            clearComposition();
        }
        break;
    case FUNCTION_FINALIZE_TEXTSTORE:
    case FUNCTION_FINALIZE_CANDIDATELIST:
    case FUNCTION_FINALIZE_CANDIDATELISTForVKReturn:
    case FUNCTION_SELECT_BY_NUMBER:
    case FUNCTION_TOGGLE_IME_MODE:
    case FUNCTION_PUNCTUATION:
    case FUNCTION_DOUBLE_SINGLE_BYTE:
        clearComposition();
        break;
    default:
        break;
    }
}

DeferredKeyFailureReason SupersededReason()
{
    return DeferredKeyFailureReason::Superseded;
}
} // namespace

// ---------------------------------------------------------------------------------------------------
// 入口
// ---------------------------------------------------------------------------------------------------

bool TextService::HandleKey(const KeyInput &input)
{
    BindScope bind(this);
    if (input.selfGenerated)
    {
        // 本输入法自己合成的光标移动（参考实现：SendInput 的 dwExtraInfo 标记）。
        return false;
    }
    KeyboardState::Current().Update(input);
    switch (input.kind)
    {
    case KeyInput::Kind::KeyDown:
        return _OnKeyDown(input);
    case KeyInput::Kind::KeyUp:
        return _OnKeyUp(input);
    case KeyInput::Kind::ModifierDown:
    case KeyInput::Kind::ModifierUp:
        _OnModifier(input);
        return false;
    }
    return false;
}

bool TextService::_OnKeyDown(const KeyInput &input)
{
    Global::UpdateModifiers(input);
    _TrackModifierHotkeyArming(input.vk, input.repeat, false);
    if (IsShiftVk(input.vk))
    {
        return false;
    }
    const bool zhuyin = _client && IsImeOpen() && !IsJapaneseMode() && !_composing &&
                        !(TemporaryJapanesePolicy() & FanyImeTemporaryJapanese::EnglishCandidates) &&
                        GetConfiguredActiveInputScheme() == SchemeType::Zhuyin;
    if (_zhuyin.Composing() && (!zhuyin || input.mods.ctrl || input.mods.win || input.mods.alt))
        _zhuyin.Finish(_client);
    if (zhuyin && !input.mods.win && !input.mods.ctrl && !input.mods.alt)
    {
        if (TipIsSecureEventInputEnabled())
            return false;
        return _zhuyin.Handle(input, *_client);
    }
    BOOL eaten = FALSE;
    const std::uint64_t focusGeneration = _deferredKeyFocusGeneration;
    // 只在分类这一键时有效（排队的键带着分类结果重放，不再查扫描码）。
    _keyScanCode = input.scanCode;
    (void)_DispatchKeyDown(input.vk, input.repeat, input.wch, nullptr, nullptr, true, focusGeneration, 0, &eaten);
    _keyScanCode = 0;
    if (input.vk == VK_ESCAPE && !_IsKeyboardDisabled())
    {
        _ApplyVimModeEscape(input.vk, input.repeat, eaten != FALSE);
    }
    if (!eaten)
    {
        _NotePassthroughStatistics(input.vk, input.wch, input.timeMs);
    }
    return eaten != FALSE;
}

bool TextService::_OnKeyUp(const KeyInput &input)
{
    Global::UpdateModifiers(input);
    if (_HasDeferredKeyBarrier())
    {
        return false;
    }
    _KEYSTROKE_STATE keystrokeState{};
    WCHAR wch = L'\0';
    UINT code = 0;
    _keyScanCode = input.scanCode;
    const BOOL eaten = _IsKeyEaten(input.vk, input.wch, &code, &wch, &keystrokeState);
    _keyScanCode = 0;
    return eaten != FALSE;
}

// NSEventTypeFlagsChanged：修饰键本身的按下 / 抬起。参考实现里这些是 VK_SHIFT / VK_CONTROL 的 KeyDown /
// KeyUp（OnTestKeyDown 的 arming、OnTestKeyUp 的单按切换），Caps Lock 是 OnTestKeyDown 的 IsFreshCapsLockKeyDown。
void TextService::_OnModifier(const KeyInput &input)
{
    Global::UpdateModifiers(input);
    const bool isUp = input.kind == KeyInput::Kind::ModifierUp;
    if (input.vk == VK_CAPITAL)
    {
        const bool capsLockOn = input.mods.capsLock;
        if (!_capsLockKnown || _capsLockState != capsLockOn)
        {
            _capsLockKnown = true;
            _capsLockState = capsLockOn;
            _ApplyCapsLockKeyDownSideEffects(capsLockOn);
        }
        return;
    }
    if (!isUp)
    {
        _TrackModifierHotkeyArming(input.vk, input.repeat, false);
        return;
    }
    if (IsShiftVk(input.vk) || IsControlVk(input.vk))
    {
        (IsShiftVk(input.vk) ? _shiftHeld : _ctrlHeld) = false;
        _modifierReleasedAt = std::chrono::steady_clock::now();
    }
    if (IsShiftVk(input.vk))
    {
        // 二三候选键是左右 Shift 且有输入时，这次单按松开选词，不再切换中英文；它同样解除判定。
        CompositionEngine::PreservedKey hotkey = CompositionEngine::PreservedKey::None;
        BOOL queued = FALSE;
        if (!_TryQueueCandidateSlotRelease(input.vk, input.rightSide) && _MatchModifierReleaseHotkey(input.vk, &hotkey))
        {
            (void)_QueueInputHotkey(hotkey, &queued);
        }
        ClearReleasedShiftModifierState();
        return;
    }
    // 二三候选键是左右 Ctrl：放在屏障判断之前，快速打字后紧跟的 Ctrl 排在那些键后面，按它们生效后的输入判断。
    // 与切换中英文一样不吃掉这次松开。
    if (_TryQueueCandidateSlotRelease(input.vk, input.rightSide))
    {
        return;
    }
    if (_HasDeferredKeyBarrier() && !IsControlVk(input.vk))
    {
        return;
    }
    CompositionEngine::PreservedKey hotkey = CompositionEngine::PreservedKey::None;
    if (_MatchModifierReleaseHotkey(input.vk, &hotkey))
    {
        BOOL hotkeyQueued = FALSE;
        (void)_QueueInputHotkey(hotkey, &hotkeyQueued);
    }
}

// ---------------------------------------------------------------------------------------------------
// _IsKeyEaten 与相关守卫
// ---------------------------------------------------------------------------------------------------

bool TextService::_IsCompositionActiveForKeyGuard() const
{
    if (_composing)
    {
        return true;
    }
    if (_engine.GetVirtualKeyLength() > 0)
    {
        return true;
    }
    return !_wordForCreatingWord.empty();
}

bool TextService::_ApplyBackspaceHoldGuard(UINT vk, bool repeat)
{
    if (vk != VK_BACK)
    {
        return false;
    }
    if (!repeat)
    {
        _backspaceHoldArmed = _IsCompositionActiveForKeyGuard();
        return false;
    }
    return ShouldSuppressBackspaceRepeat(_backspaceHoldArmed, _IsCompositionActiveForKeyGuard(), true);
}

void TextService::_ApplyCapsLockKeyDownSideEffects(bool capsLockEnabled)
{
    Global::CapsLockEnabled.store(capsLockEnabled, std::memory_order_relaxed);
    if (_deferredKeyProjectionValid)
    {
        FanyUtils::RefreshPunctuationLockFromConfig();
        _deferredProjectedPunctuationOpen =
            Global::ResolveFollowedPunctuationOpen(_deferredProjectedImeOpen ? TRUE : FALSE) != FALSE;
    }
    _engine.SyncPunctuationWithCapsLock(capsLockEnabled);
    const bool imeOpen = _engine.GetIMEMode() != FALSE;
    _engine.SendCaretStateSwitchEvent(FanyImePipeEventType::IMESwitch, imeOpen, FanyImeCaretStateTrigger::CapsLockEdge,
                                      capsLockEnabled);
    _NotifyStatusObserver();
}

BOOL TextService::_IsKeyEaten(UINT codeIn, WCHAR translatedWch, UINT *pCodeOut, WCHAR *pwch,
                              _KEYSTROKE_STATE *pKeyState, bool freshCompositionState)
{
    *pCodeOut = codeIn;

    const BOOL isOpen = _engine.GetIMEMode();
    const BOOL isDoubleSingleByte = _engine.GetDoubleSingleByteMode();
    const BOOL isPunctuation = _engine.GetPunctuationMode();

    if (pKeyState)
    {
        pKeyState->Category = CATEGORY_NONE;
        pKeyState->Function = FUNCTION_NONE;
    }
    if (pwch)
    {
        *pwch = L'\0';
    }

    if (_IsKeyboardDisabled())
    {
        return FALSE;
    }

    BOOL isTouchKeyboardSpecialKeys = FALSE;
    WCHAR wch = translatedWch;
    *pCodeOut = VKeyFromVKPacketAndWchar(codeIn, wch);
    if ((wch == THIRDPARTY_NEXTPAGE) || (wch == THIRDPARTY_PREVPAGE))
    {
        isTouchKeyboardSpecialKeys = TRUE;
        if (pwch)
        {
            *pwch = wch;
        }
    }

    if (!isOpen && !isDoubleSingleByte && !isPunctuation)
    {
        return isTouchKeyboardSpecialKeys;
    }

    if (pwch)
    {
        *pwch = wch;
    }

    CompositionEngine *pCompositionProcessorEngine = &_engine;

    if (isOpen)
    {
        const UINT shortcutModifiers = CaptureIpcModifiers();
        if (!_serverUnavailableFallbackActive && (IsJapaneseModeToggle(*pCodeOut, shortcutModifiers) ||
                                                  IsCharacterSetInputModeToggle(*pCodeOut, shortcutModifiers)))
        {
            if (pKeyState)
            {
                pKeyState->Category = CATEGORY_COMPOSING;
                pKeyState->Function = *pCodeOut == 'R' ? FUNCTION_LANGUAGE_SWITCH_MODE : FUNCTION_TOGGLE_CHARACTER_SET;
            }
            return TRUE;
        }
        if (!_serverUnavailableFallbackActive && IsEnglishInputModeToggle(*pCodeOut, shortcutModifiers))
        {
            if (pKeyState)
            {
                pKeyState->Category = CATEGORY_COMPOSING;
                pKeyState->Function = FUNCTION_TOGGLE_ENGLISH_CANDIDATES;
            }
            return TRUE;
        }

        if (!freshCompositionState &&
            ((_candidateMode != CANDIDATE_NONE && (IsTranslationCommitShortcut(*pCodeOut, shortcutModifiers) ||
                                                   IsTranslationDigitShortcut(*pCodeOut, shortcutModifiers))) ||
             (!_serverUnavailableFallbackActive && IsDrDictLookupShortcut(*pCodeOut, shortcutModifiers)) ||
             (!_serverUnavailableFallbackActive && pCompositionProcessorEngine->GetVirtualKeyLength() > 0 &&
              IsPinyinCommitShortcut(*pCodeOut, shortcutModifiers))))
        {
            if (pKeyState)
            {
                pKeyState->Category = CATEGORY_CANDIDATE;
                pKeyState->Function = FUNCTION_SERVER_CANDIDATE_KEY;
            }
            return TRUE;
        }

        // Other Ctrl/Alt/Windows combinations belong to the application.
        // macOS：Option → Alt，Command → Win（docs/porting-log.md），Cmd+C 等一律交还宿主。
        if ((shortcutModifiers & 0b00000110u) != 0 || IsWinKeyDown())
        {
            const KEYSTROKE_FUNCTION segmentEdit = SegmentEditFunction(*pCodeOut, shortcutModifiers);
            if (segmentEdit != FUNCTION_NONE && _IsCompositionActiveForKeyGuard())
            {
                if (pKeyState)
                {
                    pKeyState->Category = CATEGORY_COMPOSING;
                    pKeyState->Function = segmentEdit;
                }
                return TRUE;
            }
            return isTouchKeyboardSpecialKeys;
        }

        const bool isComposing = freshCompositionState ? false : _composing;
        const CANDIDATE_MODE candidateMode = freshCompositionState ? CANDIDATE_NONE : _candidateMode;
        const bool isCapsLockOn = (KeyboardState::Current().GetKeyState(VK_CAPITAL) & 0x0001) != 0;
        const bool isInputInProgress = !freshCompositionState &&
                                       (isComposing || (candidateMode != CANDIDATE_NONE) ||
                                        pCompositionProcessorEngine->GetVirtualKeyLength() > 0);

        if (ShouldPassCapsLockAlphabet(isCapsLockOn, isInputInProgress, *pCodeOut, wch))
        {
            return isTouchKeyboardSpecialKeys;
        }

        const auto &buffer = pCompositionProcessorEngine->GetKeystrokeBuffer();
        if (!freshCompositionState &&
            FanyImeTemporaryJapanese::RouteRomajiUnitEdit(
                Global::JapaneseInputModeEnabled.load(), GetTemporaryJapanesePolicy(), buffer.data(), buffer.size(),
                pCompositionProcessorEngine->GetCaretPosition(), *pCodeOut, wch, shortcutModifiers))
        {
            if (pKeyState)
            {
                pKeyState->Category = CATEGORY_CANDIDATE;
                pKeyState->Function = FUNCTION_ROMAJI_UNIT_EDIT;
            }
            return TRUE;
        }
        if (ClassifyJisKana(*pCodeOut, _keyScanCode, shortcutModifiers, Global::JapaneseInputModeEnabled.load(),
                            GetTemporaryJapanesePolicy(), buffer.data(), freshCompositionState ? 0 : buffer.size(),
                            wch))
        {
            if (pwch)
                *pwch = wch;
            if (pKeyState)
            {
                pKeyState->Category = CATEGORY_CANDIDATE;
                pKeyState->Function = FUNCTION_JIS_KANA;
            }
            return TRUE;
        }

        if (SupportsJapaneseStandaloneMarks() &&
            FanyImeTemporaryJapanese::RouteStandaloneMark(
                Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed), GetTemporaryJapanesePolicy(),
                buffer.data(), freshCompositionState ? 0 : buffer.size(), *pCodeOut, wch, shortcutModifiers))
        {
            if (pKeyState)
            {
                pKeyState->Category = CATEGORY_CANDIDATE;
                pKeyState->Function = FUNCTION_SERVER_CANDIDATE_KEY;
            }
            return TRUE;
        }

        WCHAR classifyWch = wch;
        const BOOL ret = freshCompositionState
                             ? pCompositionProcessorEngine->IsVirtualKeyNeedForFreshComposition(*pCodeOut, &classifyWch,
                                                                                                 pKeyState)
                             : pCompositionProcessorEngine->IsVirtualKeyNeed(*pCodeOut, &classifyWch, isComposing,
                                                                             candidateMode, _isCandidateWithWildcard,
                                                                             shortcutModifiers,
                                                                             pKeyState);
        if (ret)
        {
            return TRUE;
        }

        if (isPunctuation && !isDoubleSingleByte && !isComposing && candidateMode == CANDIDATE_NONE &&
            !Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed))
        {
            if (wch == L' ' && _CanInterceptSmartPunctuationConvert())
            {
                if (pKeyState)
                {
                    pKeyState->Category = CATEGORY_COMPOSING;
                    pKeyState->Function = FUNCTION_SMART_PUNCTUATION_CONVERT;
                }
                return TRUE;
            }
            if (*pCodeOut != VK_DECIMAL && _CanInterceptSmartPunctuationRevert(wch))
            {
                if (pKeyState)
                {
                    pKeyState->Category = CATEGORY_COMPOSING;
                    pKeyState->Function = FUNCTION_SMART_PUNCTUATION_REVERT;
                }
                return TRUE;
            }
        }
    }

    // Punctuation（小键盘 / 仍是应用的 /）
    if (*pCodeOut != VK_DIVIDE && pCompositionProcessorEngine->IsPunctuation(wch))
    {
        const CANDIDATE_MODE candidateMode = freshCompositionState ? CANDIDATE_NONE : _candidateMode;
        if ((candidateMode == CANDIDATE_NONE || candidateMode == CANDIDATE_INCREMENTAL) && isPunctuation)
        {
            if (pKeyState)
            {
                pKeyState->Category = CATEGORY_COMPOSING;
                pKeyState->Function = FUNCTION_PUNCTUATION;
            }
            return TRUE;
        }
    }

    // Double/Single byte
    if (isDoubleSingleByte && pCompositionProcessorEngine->IsDoubleSingleByte(wch))
    {
        if ((freshCompositionState ? CANDIDATE_NONE : _candidateMode) == CANDIDATE_NONE)
        {
            if (pKeyState)
            {
                pKeyState->Category = CATEGORY_COMPOSING;
                pKeyState->Function = FUNCTION_DOUBLE_SINGLE_BYTE;
            }
            return TRUE;
        }
    }

    return isTouchKeyboardSpecialKeys;
}

void TextService::_NotePassthroughStatistics(UINT virtualKey, WCHAR wch, std::uint64_t messageTime)
{
    if (!Global::StatisticsEnabled.load(std::memory_order_relaxed))
    {
        return;
    }
    if (virtualKey != 0 && virtualKey == _passthroughStatsVirtualKey && messageTime == _passthroughStatsMessageTime)
    {
        _passthroughStatsVirtualKey = 0;
        return;
    }
    const UINT modifiers = CaptureIpcModifiers();
    const bool ctrlDown = (modifiers & 0b00000010u) != 0;
    const bool altDown = (modifiers & 0b00000100u) != 0;
    const bool counted = MsimeStats::ShouldCountPassthroughChar(wch, false, false, _IsKeyboardDisabled(), ctrlDown,
                                                                altDown, IsWinKeyDown());
    if (!counted)
    {
        return;
    }
    _passthroughStatsVirtualKey = virtualKey;
    _passthroughStatsMessageTime = messageTime;
    MsimeStats::QueueStatisticsEvent(MsimeStats::ClassifyText(&wch, 1));
}

void TextService::_ApplyVimModeEscape(UINT key, bool repeat, bool eaten)
{
    const bool compositionActive = _IsCompositionActiveForKeyGuard() || _candidateMode != CANDIDATE_NONE;
    if (!VimMode::ShouldSwitchToEnglish(key, eaten, repeat, CaptureIpcModifiers(), IsWinKeyDown(), compositionActive,
                                        _HasDeferredKeyBarrier()) ||
        !_engine.GetIMEMode() || _client == nullptr ||
        !FanyUtils::ReadConfiguredVimMode(_client->BundleIdentifier(), _client->ApplicationName()))
    {
        return;
    }
    _engine.SetIMEMode(FALSE);
    _engine.SetPunctuationMode(FALSE);
}

// ---------------------------------------------------------------------------------------------------
// _DispatchKeyDown（KeyEventSink.cpp）
// ---------------------------------------------------------------------------------------------------

TextService::KeyDownDispatchResult TextService::_DispatchKeyDown(UINT vk, bool repeat, WCHAR translatedWch,
                                                                 const UINT *modifiersDown,
                                                                 const _KEYSTROKE_STATE *prevalidatedKeyState,
                                                                 bool canDefer, std::uint64_t expectedFocusGeneration,
                                                                 std::uint64_t deferredReplayToken, BOOL *pIsEaten)
{
    if (_ApplyBackspaceHoldGuard(vk, repeat))
    {
        *pIsEaten = TRUE;
        _NoteKeyForSmartPunctuation(VK_BACK, L'\b', true, FUNCTION_BACKSPACE);
        if (deferredReplayToken != 0)
        {
            _CompleteDeferredKeyReplay(deferredReplayToken);
        }
        return KeyDownDispatchResult::Complete;
    }

    _KEYSTROKE_STATE KeystrokeState{};
    WCHAR wch = L'\0';
    UINT code = 0;
    std::uint64_t requestId = FANY_IME_NO_REQUEST_ID;
    const UINT capturedModifiers = modifiersDown ? *modifiersDown : CaptureIpcModifiers();

    if (canDefer && prevalidatedKeyState == nullptr)
    {
        _KEYSTROKE_STATE probeState{};
        WCHAR probeWch = L'\0';
        UINT probeCode = 0;
        if (_IsKeyEaten(vk, translatedWch, &probeCode, &probeWch, &probeState) &&
            (probeState.Function == FUNCTION_SMART_PUNCTUATION_CONVERT ||
             probeState.Function == FUNCTION_SMART_PUNCTUATION_REVERT))
        {
            *pIsEaten = TRUE;
            if (expectedFocusGeneration != 0 && expectedFocusGeneration == _deferredKeyFocusGeneration)
            {
                (void)_HandleSmartPunctuation(probeWch, probeState.Function);
            }
            return KeyDownDispatchResult::Complete;
        }
    }

    if (canDefer && prevalidatedKeyState == nullptr)
    {
        CompositionEngine::PreservedKey hotkey = CompositionEngine::PreservedKey::None;
        if (_MatchChordInputHotkey(vk, &hotkey) && (!_HasDeferredKeyBarrier() || _CanQueueHotkeyBehindBarrier(hotkey)))
        {
            _shiftHotkeyArmed = false;
            _ctrlHotkeyArmed = false;
            if (expectedFocusGeneration == 0 || expectedFocusGeneration != _deferredKeyFocusGeneration)
            {
                *pIsEaten = TRUE;
                return KeyDownDispatchResult::Complete;
            }
            (void)_QueueInputHotkey(hotkey, pIsEaten);
            return KeyDownDispatchResult::Complete;
        }
    }

    if (canDefer && _HasDeferredKeyBarrier())
    {
        // 焦点握手尚未结束时，首个独立标点也须在宿主返回前交付。不能越过已排队的键。
        if (_activated && !IsFocusSessionReady() && !_localSessionResetPending && !_focusResetPending &&
            !_hasDeferredKeyInFlight && _deferredKeyDowns.empty() && !_composing && _candidateMode == CANDIDATE_NONE &&
            expectedFocusGeneration != 0 && expectedFocusGeneration == _deferredKeyFocusGeneration &&
            _IsKeyEaten(vk, translatedWch, &code, &wch, &KeystrokeState) && KeystrokeState.Function == FUNCTION_PUNCTUATION)
        {
            _NoteKeyForSmartPunctuation(code, wch, true, KeystrokeState.Function);
            *pIsEaten = SUCCEEDED(_HandleDirectPunctuation(code, wch, FANY_IME_NO_REQUEST_ID, {}));
            return KeyDownDispatchResult::Complete;
        }
        if (!_DeferredKeyQueueHasCapacity() ||
            !_ClassifyDeferredKeyDown(vk, repeat, translatedWch, &capturedModifiers, &wch, &code, &KeystrokeState))
        {
            if (code == 0 && wch == L'\0')
            {
                wch = translatedWch;
                code = VKeyFromVKPacketAndWchar(vk, wch);
            }
            _NoteKeyForSmartPunctuation(code, wch, false, FUNCTION_NONE);
            *pIsEaten = FALSE;
            return KeyDownDispatchResult::Complete;
        }
        if (expectedFocusGeneration == 0 || expectedFocusGeneration != _deferredKeyFocusGeneration)
        {
            *pIsEaten = TRUE;
            return KeyDownDispatchResult::Complete;
        }
        _NoteKeyForSmartPunctuation(code, wch, true, KeystrokeState.Function);
        *pIsEaten = _QueueDeferredKeyDown(vk, repeat, wch, capturedModifiers, KeystrokeState) ? TRUE : FALSE;
        return KeyDownDispatchResult::Complete;
    }

    if (prevalidatedKeyState != nullptr)
    {
        KeystrokeState = *prevalidatedKeyState;
        wch = translatedWch;
        code = VKeyFromVKPacketAndWchar(vk, wch);
        *pIsEaten = TRUE;
    }
    else
    {
        *pIsEaten = _IsKeyEaten(vk, translatedWch, &code, &wch, &KeystrokeState);
    }
    _NoteKeyForSmartPunctuation(code, wch, *pIsEaten ? true : false, KeystrokeState.Function);

    if (*pIsEaten && (KeystrokeState.Function == FUNCTION_SMART_PUNCTUATION_CONVERT ||
                      KeystrokeState.Function == FUNCTION_SMART_PUNCTUATION_REVERT))
    {
        (void)_HandleSmartPunctuation(wch, KeystrokeState.Function);
        if (deferredReplayToken != 0)
        {
            _CompleteDeferredKeyReplay(deferredReplayToken);
        }
        return KeyDownDispatchResult::Complete;
    }

    if (expectedFocusGeneration == 0 || expectedFocusGeneration != _deferredKeyFocusGeneration)
    {
        *pIsEaten = TRUE;
        return KeyDownDispatchResult::Complete;
    }

    if (_localSessionResetPending)
    {
        if (!canDefer)
        {
            return KeyDownDispatchResult::Superseded;
        }
        if (!_DeferredKeyQueueHasCapacity() ||
            !_ClassifyDeferredKeyDown(vk, repeat, translatedWch, &capturedModifiers, &wch, &code, &KeystrokeState) ||
            !_QueueDeferredKeyDown(vk, repeat, wch, capturedModifiers, KeystrokeState))
        {
            *pIsEaten = FALSE;
        }
        return KeyDownDispatchResult::Complete;
    }

    if (canDefer && *pIsEaten && (KeystrokeState.Category != CATEGORY_NONE || KeystrokeState.Function != FUNCTION_NONE))
    {
        // Every IME-owned key gets a dispatch token first, so a failure after the
        // write takes the same _FailDeferredKey path as a queued key.
        const bool healthyImmediateDispatch = _deferredKeyDowns.empty() && !_hasDeferredKeyInFlight;
        const bool queued = _QueueDeferredKeyDown(vk, repeat, wch, capturedModifiers, KeystrokeState,
                                                  /*scheduleDrain=*/!healthyImmediateDispatch);
        *pIsEaten = queued ? TRUE : FALSE;
        if (queued && healthyImmediateDispatch)
        {
            _DrainOneDeferredKeyDown();
            _ScheduleDeferredKeyDownDrain();
        }
        return KeyDownDispatchResult::Complete;
    }

    const bool isNoOpForwardDelete = KeystrokeState.Function == FUNCTION_DELETE &&
                                     _engine.GetCaretPosition() >= _engine.GetVirtualKeyLength();

    if (*pIsEaten && !isNoOpForwardDelete)
    {
        // Only the replayed key sees the actual spelling returned by the preceding
        // CompositionRestored. A queued backspace can arrive before that reply.
        const auto groups = Global::PagingHelpcodeKeys.load(std::memory_order_relaxed);
        const bool afterPaging = _pagingHelpcodeHint;
        if (KeystrokeState.Function != FUNCTION_SERVER_CANDIDATE_KEY || (code != VK_UP && code != VK_DOWN))
            _pagingHelpcodeHint = KeystrokeState.Function == FUNCTION_SERVER_CANDIDATE_KEY &&
                                  (groups & FanyImePagingHelpcode::GroupForKey(code));
        bool pagingLetter = false;
        bool pagingBackspace = false;
        if (groups && SupportsCompositionRestore() &&
            ((afterPaging && KeystrokeState.Function == FUNCTION_INPUT && code >= 'A' && code <= 'Z') ||
             (KeystrokeState.Function == FUNCTION_BACKSPACE && code == VK_BACK)))
        {
            const auto &raw = _engine.GetKeystrokeBuffer();
            const auto caret = _engine.GetCaretPosition();
            const bool japanese = FanyImeTemporaryJapanese::IsMode(IsJapaneseMode(), GetTemporaryJapanesePolicy(),
                                                                     raw.data(), raw.size());
            pagingLetter = !japanese && code != VK_BACK &&
                           FanyImePagingHelpcode::AcceptsLetterAt(raw.data(), raw.size(), caret);
            pagingBackspace = !japanese && code == VK_BACK &&
                              FanyImePagingHelpcode::IsHelpcodeBackspaceAt(raw.data(), raw.size(), caret);
            if (pagingLetter || pagingBackspace)
            {
                KeystrokeState.Category = CATEGORY_COMPOSING;
                KeystrokeState.Function = FUNCTION_SERVER_COMPOSITION_REWRITE;
                // Only the server knows if this backspace restored a non-first page.
                _pagingHelpcodeHint = pagingBackspace;
            }
        }
        if ((KeystrokeState.Function == FUNCTION_INPUT || pagingLetter) &&
            _engine.GetVirtualKeyLength() + (pagingLetter ? 2 : 1) > MAX_PINYIN_LENGTH)
        {
            if (deferredReplayToken != 0)
            {
                _CompleteDeferredKeyReplay(deferredReplayToken);
            }
            return KeyDownDispatchResult::Complete;
        }
        if (KeystrokeState.Function == FUNCTION_TOGGLE_CHARACTER_SET && !SupportsCharacterSetShortcut())
        {
            return KeyDownDispatchResult::Complete;
        }
        if (KeystrokeState.Function == FUNCTION_LANGUAGE_SWITCH_MODE &&
            !(code == 'R' ? SupportsJapaneseModeShortcut() : SupportsLanguageSwitchTarget()))
        {
            _ResetSessionAfterFailure(DeferredKeyFailureKind::Resync);
            return KeyDownDispatchResult::Complete;
        }
        const bool sendInputStateAction =
            KeystrokeState.Function == FUNCTION_TOGGLE_ENGLISH_CANDIDATES && SupportsInputStateShortcuts();
        if (KeystrokeState.Function == FUNCTION_TOGGLE_ENGLISH_CANDIDATES && !sendInputStateAction &&
            !IsLegacyEnglishInputModeToggle(code, capturedModifiers))
        {
            _ResetSessionAfterFailure(DeferredKeyFailureKind::Resync);
            return KeyDownDispatchResult::Complete;
        }
        UINT modifiersForServer = capturedModifiers;
        if (KeystrokeState.Function == FUNCTION_ROMAJI_UNIT_EDIT)
            modifiersForServer |= FanyImePipeFlags::JapaneseUnitEditKey;
        if (KeystrokeState.Function == FUNCTION_JIS_KANA)
            modifiersForServer |= FanyImePipeFlags::JapaneseKanaKey;
        if (KeystrokeState.Function == FUNCTION_SERVER_CANDIDATE_KEY && SupportsJapaneseStandaloneMarks() &&
            FanyImeTemporaryJapanese::JapaneseMark(wch))
            modifiersForServer |= FanyImePipeFlags::JapaneseMarkRequest;
        if (KeystrokeState.Function == FUNCTION_SERVER_COMPOSITION_REWRITE)
        {
            if (pagingLetter || pagingBackspace)
                modifiersForServer |= FanyImePipeFlags::PagingHelpcodeRewrite;
            else if (UsesDirectHelpcodeEndTrigger())
                modifiersForServer |= FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite;
            else
                KeystrokeState.Function = code == VK_BACK ? FUNCTION_BACKSPACE : FUNCTION_PUNCTUATION;
        }
        if (KeystrokeState.Function == FUNCTION_MOVE_LEFT_CANDIDATE ||
            KeystrokeState.Function == FUNCTION_MOVE_RIGHT_CANDIDATE)
        {
            if (UsesHorizontalArrowSelection())
                modifiersForServer |= FanyImePipeFlags::HorizontalArrowSelection;
            else
                KeystrokeState.Function =
                    KeystrokeState.Function == FUNCTION_MOVE_LEFT_CANDIDATE ? FUNCTION_MOVE_LEFT : FUNCTION_MOVE_RIGHT;
        }
        if (KeystrokeState.Function == FUNCTION_SELECT_BY_NUMBER &&
            FanyImeCandidateSelectKeys::SlotForKey(code, wch) >= 0)
        {
            // 二三候选键（; ' 或松开的左右 Shift / Ctrl）：Server 见到这个标记就把它改写成数字 2 / 3，之后与数字选词
            // 同一条路径。分类时已经按当时的设置判过，这里不再查：设置刚改时两边仍按同一颗键走。
            modifiersForServer |= FanyImePipeFlags::CandidateSlotSelect;
        }
        if (KeystrokeState.Function == FUNCTION_LANGUAGE_SWITCH_MODE)
        {
            modifiersForServer |= FanyImeMultilingualInput::EncodeLanguageSwitchRequest(
                _engine.GetIMEMode() != FALSE, Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed));
        }
        // 敏感输入框（参考实现：输入范围是密码 / PIN）。macOS：系统打开了安全输入（密码框获得焦点时
        // 由宿主打开；这时系统通常已经把输入源切走，这里是兜底）。
        if (Global::AiContextUploadEnabled.load(std::memory_order_relaxed) && !_composing &&
            TipIsSecureEventInputEnabled())
        {
            modifiersForServer |= FanyImePipeFlags::SensitiveField;
        }

        int keyPoint[2] = {0, kInvalidCaretY};
        const bool includeCaretAnchor =
            KeystrokeState.Function == FUNCTION_TOGGLE_CHARACTER_SET && SupportsCaretStateIndicator();
        if (includeCaretAnchor && _client)
        {
            int point[2] = {0, 0};
            if (_client->CaretAnchor(point))
            {
                keyPoint[0] = point[0];
                keyPoint[1] = point[1];
            }
        }
        const bool sent = _SendKeyEvent(
            code, wch, modifiersForServer, includeCaretAnchor ? keyPoint : nullptr,
            sendInputStateAction ? static_cast<unsigned>(FanyImeInputStateShortcuts::Action::EnglishCandidates) : 0,
            &requestId);
        if (KeystrokeState.Function == FUNCTION_TOGGLE_ENGLISH_CANDIDATES)
            KeystrokeState.Function = FUNCTION_CANCEL;
        if (KeystrokeState.Function == FUNCTION_TOGGLE_CHARACTER_SET)
        {
            if (deferredReplayToken != 0)
            {
                _CompleteDeferredKeyReplay(deferredReplayToken);
            }
            return KeyDownDispatchResult::Complete;
        }
        if (!sent)
        {
            if (!canDefer)
            {
                return KeyDownDispatchResult::TransportFailed;
            }
            _ResetSessionAfterFailure(DeferredKeyFailureKind::Transport);
            return KeyDownDispatchResult::Complete;
        }

        PendingKeyRequest request;
        request.requestId = requestId;
        request.code = code;
        request.wch = wch;
        request.keyState = KeystrokeState;
        request.focusToken = _CaptureFocusSessionToken();
        request.compositionEpoch = _CaptureCompositionEpoch();
        request.deferredReplayToken = deferredReplayToken;

        if (KeystrokeState.Function == FUNCTION_ROMAJI_UNIT_EDIT || KeystrokeState.Function == FUNCTION_JIS_KANA ||
            KeystrokeState.Function == FUNCTION_SERVER_CANDIDATE_KEY ||
            KeystrokeState.Function == FUNCTION_SERVER_COMPOSITION_REWRITE)
        {
            request.kind = PendingKeyRequest::Kind::ServerCandidateKey;
            _AwaitKeyRequest(std::move(request));
            return deferredReplayToken != 0 ? KeyDownDispatchResult::AwaitingCompletion
                                            : KeyDownDispatchResult::Complete;
        }
        if (KeystrokeState.Function == FUNCTION_LANGUAGE_SWITCH_MODE)
        {
            request.kind = PendingKeyRequest::Kind::LanguageSwitchMode;
            _AwaitKeyRequest(std::move(request));
            return deferredReplayToken != 0 ? KeyDownDispatchResult::AwaitingCompletion
                                            : KeyDownDispatchResult::Complete;
        }
        const bool finalizeKey = KeystrokeState.Category == CATEGORY_CANDIDATE &&
                                 (KeystrokeState.Function == FUNCTION_FINALIZE_CANDIDATELIST ||
                                  KeystrokeState.Function == FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT);
        const bool convertKey = code == VK_SPACE && KeystrokeState.Function == FUNCTION_CONVERT;
        if (finalizeKey || convertKey)
        {
            request.kind = PendingKeyRequest::Kind::FinalizeCandidate;
            request.keyState.Category = CATEGORY_CANDIDATE;
            request.keyState.Function = finalizeKey ? KeystrokeState.Function : FUNCTION_FINALIZE_CANDIDATELIST;
            _AwaitKeyRequest(std::move(request));
            return deferredReplayToken != 0 ? KeyDownDispatchResult::AwaitingCompletion
                                            : KeyDownDispatchResult::Complete;
        }
        if (KeystrokeState.Function == FUNCTION_PUNCTUATION)
        {
            std::wstring punctuationCommitText;
            const bool shouldFinalizeHighlightedCandidateWithPunctuation =
                _candidateMode != CANDIDATE_NONE && _candidatePresenter &&
                Global::CommitWithHighlightedCandPunc.count(wch) > 0;
            if (shouldFinalizeHighlightedCandidateWithPunctuation)
            {
                punctuationCommitText.clear();
            }
            else if (code == VK_DECIMAL)
            {
                punctuationCommitText = L".";
            }
            else if (CompositionEngine::IsSmartAsciiPunctuationKey(wch) &&
                     Global::SmartPunctuationEnabled.load(std::memory_order_relaxed) &&
                     (Global::SmartPunctuationDirectDigitEnabled.load(std::memory_order_relaxed) ||
                      Global::SmartPunctuationDirectLetterEnabled.load(std::memory_order_relaxed)))
            {
                punctuationCommitText.clear();
            }
            else
            {
                const WCHAR *punctuation = _engine.GetPunctuation(wch);
                punctuationCommitText = punctuation ? punctuation : L"";
            }
            request.kind = PendingKeyRequest::Kind::PunctuationCommit;
            request.prefetchedText = std::move(punctuationCommitText);
            // kitty 会在 interpretKeyEvents: 返回时检查是否收到 insertText:，没有就发送原键。
            // 独立标点完全由本地解析，按键仍按序发给 worker，但不等待异步回执。
            if (!_composing && _candidateMode == CANDIDATE_NONE)
                _RunPunctuationCommit(request);
            else
                _AwaitKeyRequest(std::move(request));
            return deferredReplayToken != 0 ? KeyDownDispatchResult::AwaitingCompletion
                                            : KeyDownDispatchResult::Complete;
        }
        if (KeystrokeState.Function == FUNCTION_SELECT_BY_NUMBER)
        {
            request.kind = PendingKeyRequest::Kind::NumberCommit;
            _AwaitKeyRequest(std::move(request));
            return deferredReplayToken != 0 ? KeyDownDispatchResult::AwaitingCompletion
                                            : KeyDownDispatchResult::Complete;
        }
        if (code == VK_ESCAPE)
        {
            request.keyState.Category = CATEGORY_COMPOSING;
        }
        if (_KeyStateNeedsServerReply(request.keyState, code))
        {
            request.kind = PendingKeyRequest::Kind::KeyHandler;
            _AwaitKeyRequest(std::move(request));
            return deferredReplayToken != 0 ? KeyDownDispatchResult::AwaitingCompletion
                                            : KeyDownDispatchResult::Complete;
        }
        // 处理函数不读这个键的回复（raw 预编辑下的字母、光标移动……）：立刻应用，server 照常按顺序处理。
        _InvokeKeyHandler(code, wch, request.keyState, requestId, {}, deferredReplayToken);
        return deferredReplayToken != 0 ? KeyDownDispatchResult::AwaitingCompletion : KeyDownDispatchResult::Complete;
    }

    if (*pIsEaten)
    {
        if (code == VK_ESCAPE)
        {
            KeystrokeState.Category = CATEGORY_COMPOSING;
        }
        _InvokeKeyHandler(code, wch, KeystrokeState, requestId, {}, deferredReplayToken);
        if (deferredReplayToken != 0)
        {
            return KeyDownDispatchResult::AwaitingCompletion;
        }
    }
    else if (KeystrokeState.Category == CATEGORY_INVOKE_COMPOSITION_EDIT_SESSION)
    {
        KeystrokeState.Category = CATEGORY_COMPOSING;
        _InvokeKeyHandler(code, wch, KeystrokeState, FANY_IME_NO_REQUEST_ID);
    }
    return KeyDownDispatchResult::Complete;
}

// 处理函数会不会读这个键的回复（决定先等 server 处理完，还是立刻应用）。与 KeyHandler.cpp 里
// TryReadDataFromServerPipeWithTimeout 的调用条件一一对应。
bool TextService::_KeyStateNeedsServerReply(const _KEYSTROKE_STATE &keyState, UINT code) const
{
    const bool pinyinPreedit = GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin;
    const bool creatingWord = !_wordForCreatingWord.empty();
    switch (keyState.Function)
    {
    case FUNCTION_INPUT:
    case FUNCTION_FINALIZE_TEXTSTORE_AND_INPUT:
    case FUNCTION_DELETE:
        return pinyinPreedit;
    case FUNCTION_BACKSPACE:
        return pinyinPreedit || (creatingWord && SupportsCompositionRestore());
    case FUNCTION_BACKSPACE_SEGMENT:
    case FUNCTION_MOVE_LEFT_SEGMENT:
    case FUNCTION_MOVE_RIGHT_SEGMENT:
    case FUNCTION_MOVE_LEFT_CANDIDATE:
    case FUNCTION_MOVE_RIGHT_CANDIDATE:
        return SupportsCompositionRestore() || pinyinPreedit;
    case FUNCTION_CANCEL:
        return code == VK_ESCAPE && creatingWord && SupportsCompositionRestore();
    default:
        return false;
    }
}

void TextService::_DispatchPreservedKey(CompositionEngine::PreservedKey key, BOOL *pIsEaten,
                                        std::uint64_t expectedFocusGeneration, bool isPrevalidated,
                                        std::uint64_t deferredReplayToken)
{
    *pIsEaten = FALSE;
    if (expectedFocusGeneration == 0 || expectedFocusGeneration != _deferredKeyFocusGeneration)
    {
        return;
    }
    BOOL needToggleIMEMode = FALSE;
    _engine.OnPreservedKey(key, pIsEaten, &needToggleIMEMode, isPrevalidated ? TRUE : FALSE,
                           _serverUnavailableFallbackActive ? FALSE : TRUE);
    if (needToggleIMEMode && expectedFocusGeneration == _deferredKeyFocusGeneration)
    {
        if (deferredReplayToken != 0 && _localSessionResetPending)
        {
            _FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::TransportBroken);
            return;
        }
        _KEYSTROKE_STATE keyState{};
        keyState.Category = CATEGORY_COMPOSING;
        keyState.Function = FUNCTION_TOGGLE_IME_MODE;
        _InvokeKeyHandler(0, L'\0', keyState, FANY_IME_NO_REQUEST_ID, {}, deferredReplayToken);
    }
}

// ---------------------------------------------------------------------------------------------------
// 热键（KeyEventSink_Hotkeys.cpp）
// ---------------------------------------------------------------------------------------------------

void TextService::_TrackModifierHotkeyArming(UINT code, bool repeat, bool isKeyUp)
{
    if (isKeyUp)
    {
        return;
    }
    const bool isShift = IsShiftVk(code);
    const bool isCtrl = IsControlVk(code);
    const bool isOtherModifier = IsAltVk(code) || IsWinVk(code);
    if (!isShift && !isCtrl && !isOtherModifier)
    {
        _shiftHotkeyArmed = false;
        _ctrlHotkeyArmed = false;
        const KeyModifiers &held = KeyboardState::Current().Modifiers();
        _modifierUsedInChord = held.shift || held.ctrl;
        _shiftHeld = _shiftHeld && held.shift;
        _ctrlHeld = _ctrlHeld && held.ctrl;
        return;
    }
    if (repeat)
    {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    // Chromium 把每个修饰键事件送两遍，打字快时第二个「按下」会排到字符键后面，甚至紧跟在松开之后。那不是新的
    // 一次单按，否则打完「？」就切成英文。
    if (isShift || isCtrl)
    {
        constexpr auto kDuplicateWindow = std::chrono::milliseconds(15);
        bool &held = isShift ? _shiftHeld : _ctrlHeld;
        if ((held && _modifierUsedInChord) || now - _modifierReleasedAt < kDuplicateWindow)
        {
            return;
        }
        held = true;
        _modifierUsedInChord = false;
    }
    // 参考实现用 GetAsyncKeyState 看其他修饰键；普通键在 Shift 按住期间按下会走上面的分支解除 arming。
    // macOS 不保证每个按键的抬起都送到输入法，所以不看「还有别的键按着」的记录。
    if (isShift && IsOnlyModifierPhysicallyDown(VK_SHIFT))
    {
        _shiftHotkeyArmed = true;
        _ctrlHotkeyArmed = false;
        _modifierHotkeyExpire = now + kModifierHotkeyToggleLimit;
        return;
    }
    if (isCtrl && IsOnlyModifierPhysicallyDown(VK_CONTROL))
    {
        _ctrlHotkeyArmed = true;
        _shiftHotkeyArmed = false;
        _modifierHotkeyExpire = now + kModifierHotkeyToggleLimit;
        return;
    }
    _shiftHotkeyArmed = false;
    _ctrlHotkeyArmed = false;
}

bool TextService::_MatchChordInputHotkey(UINT code, CompositionEngine::PreservedKey *hotkey) const
{
    const KeyModifiers &m = KeyboardState::Current().Modifiers();
    const auto hotkeys = FanyUtils::ReadConfiguredSwitchLanguageHotkeys();
    if (code == VK_SPACE && m.ctrl && m.alt && !m.shift && hotkeys.ctrl_alt_space)
    {
        *hotkey = CompositionEngine::PreservedKey::ImeMode02;
        return true;
    }
    const unsigned modifiers = (m.shift ? FanyImeKeyChord::Shift : 0) | (m.ctrl ? FanyImeKeyChord::Control : 0) |
                               (m.alt ? FanyImeKeyChord::Alt : 0) | (m.win ? FanyImeKeyChord::Win : 0);
    const auto action = hotkeys.input_state.Match(code, modifiers);
    if (action == FanyImeInputStateShortcuts::Action::FullWidth)
    {
        *hotkey = CompositionEngine::PreservedKey::DoubleSingleByte;
        return true;
    }
    if (action == FanyImeInputStateShortcuts::Action::Punctuation)
    {
        *hotkey = CompositionEngine::PreservedKey::Punctuation;
        return true;
    }
    return false;
}

bool TextService::_MatchModifierReleaseHotkey(UINT code, CompositionEngine::PreservedKey *hotkey)
{
    const auto now = std::chrono::steady_clock::now();
    const auto hotkeys = FanyUtils::ReadConfiguredSwitchLanguageHotkeys();
    if (IsShiftVk(code) && _shiftHotkeyArmed)
    {
        const bool fire = now < _modifierHotkeyExpire && hotkeys.shift;
        _shiftHotkeyArmed = false;
        _ctrlHotkeyArmed = false;
        if (fire)
        {
            *hotkey = CompositionEngine::PreservedKey::ImeMode;
            return true;
        }
        return false;
    }
    if (IsControlVk(code) && _ctrlHotkeyArmed)
    {
        const bool fire = now < _modifierHotkeyExpire && hotkeys.ctrl;
        _shiftHotkeyArmed = false;
        _ctrlHotkeyArmed = false;
        if (fire)
        {
            *hotkey = CompositionEngine::PreservedKey::ImeMode03;
            return true;
        }
        return false;
    }
    return false;
}

bool TextService::_TryQueueCandidateSlotRelease(UINT code, bool right)
{
    const bool shift = IsShiftVk(code);
    if (!shift && !IsControlVk(code))
    {
        return false;
    }
    // 单按判定与切换中英文同一份：按下时只有这一个修饰键、之后没按过别的键、500 ms 内松开。超时就不选词，
    // 判定留给 _MatchModifierReleaseHotkey 照常解除。
    if (!(shift ? _shiftHotkeyArmed : _ctrlHotkeyArmed) || std::chrono::steady_clock::now() >= _modifierHotkeyExpire)
    {
        return false;
    }

    const UINT slotVk = FanyImeCandidateSelectKeys::ModifierReleaseKey(
        Global::CandidateSelectKeys.load(std::memory_order_relaxed), shift, right);
    // 离线时没有候选权威，排进去的选词只会变成原样上屏，不如照旧切换中英文。
    if (slotVk == 0 || !_bound.mainConnected || _serverUnavailableFallbackActive || _IsKeyboardDisabled() ||
        !_DeferredKeyQueueHasCapacity())
    {
        return false;
    }

    // 「有输入」按排在前面的键都生效之后算（与延迟分类器一致）；没有在途的键时看真实状态。条件与数字选词相同：
    // 有输入串或列着候选。
    const bool imeOpen = _deferredKeyProjectionValid ? _deferredProjectedImeOpen : _engine.GetIMEMode() != FALSE;
    const bool inputActive = _deferredKeyProjectionValid
                                 ? (_deferredProjectedInputLength > 0 || _deferredProjectedCandidateActive)
                                 : (_engine.GetVirtualKeyLength() > 0 || _candidateMode != CANDIDATE_NONE);
    if (!imeOpen || !inputActive)
    {
        return false;
    }

    // 预先定好的选词键，派发时不再分类（同目标语言切换的 VK_SHIFT）：_DispatchKeyDown 见到二三候选键码就打上
    // FanyImePipeFlags::CandidateSlotSelect。
    _KEYSTROKE_STATE slotState{};
    slotState.Category = CATEGORY_CANDIDATE;
    slotState.Function = FUNCTION_SELECT_BY_NUMBER;
    if (!_QueueDeferredKeyDown(slotVk, false, L'\0', 0, slotState))
    {
        return false;
    }
    _shiftHotkeyArmed = false;
    _ctrlHotkeyArmed = false;
    return true;
}

bool TextService::_CanQueueHotkeyBehindBarrier(CompositionEngine::PreservedKey hotkey)
{
    return hotkey == CompositionEngine::PreservedKey::Punctuation ||
           hotkey == CompositionEngine::PreservedKey::DoubleSingleByte;
}

bool TextService::_QueueInputHotkey(CompositionEngine::PreservedKey hotkey, BOOL *pIsEaten)
{
    *pIsEaten = FALSE;
    if (_IsKeyboardDisabled() || !_DeferredKeyQueueHasCapacity())
    {
        return false;
    }
    if (_engine.GetPreservedKeyAction(hotkey) == CompositionEngine::PreservedKeyAction::ToggleImeMode &&
        !_serverUnavailableFallbackActive && UsesLanguageSwitchTargetRequest())
    {
        _KEYSTROKE_STATE cycleState{};
        cycleState.Category = CATEGORY_COMPOSING;
        cycleState.Function = FUNCTION_LANGUAGE_SWITCH_MODE;
        *pIsEaten = _QueueDeferredKeyDown(VK_SHIFT, false, L'\0', 0, cycleState) ? TRUE : FALSE;
    }
    else
    {
        *pIsEaten = _QueueDeferredPreservedKey(hotkey) ? TRUE : FALSE;
    }
    return *pIsEaten != FALSE;
}

// ---------------------------------------------------------------------------------------------------
// 延迟队列（KeyEventSink_DeferredKeys.cpp）
// ---------------------------------------------------------------------------------------------------

bool TextService::_HasDeferredKeyBarrier() const
{
    if (_localSessionResetPending || _focusResetPending || _activationRequired || _deferredKeyProjectionValid ||
        !_deferredKeyDowns.empty() || _hasDeferredKeyInFlight)
    {
        return true;
    }
    if (_activated)
    {
        return _expectedWorkerFocusToken == 0 || _acknowledgedWorkerFocusToken != _expectedWorkerFocusToken ||
               !_workerCommitReady;
    }
    return false;
}

bool TextService::_DeferredKeyQueueHasCapacity() const
{
    size_t deferredCount = _deferredKeyDowns.size();
    if (_hasDeferredKeyInFlight)
    {
        ++deferredCount;
    }
    return deferredCount < MAX_DEFERRED_KEY_DOWN_COUNT;
}

void TextService::_EnsureDeferredKeyProjection()
{
    if (_deferredKeyProjectionValid)
    {
        return;
    }
    _deferredKeyProjectionValid = true;
    _deferredProjectedImeOpen = _engine.GetIMEMode() != FALSE;
    _deferredProjectedJapaneseMode = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    _deferredProjectedTemporaryJapanesePolicy = GetTemporaryJapanesePolicy();
    _deferredProjectedPunctuationOpen = _engine.GetPunctuationMode() != FALSE;
    _deferredProjectedDoubleSingleByteOpen = _engine.GetDoubleSingleByteMode() != FALSE;
    _deferredProjectedInputLength = (std::min)(static_cast<size_t>(MAX_PINYIN_LENGTH), _engine.GetVirtualKeyLength());
    _deferredProjectedRawInput = _engine.GetKeystrokeBuffer();
    _deferredProjectedCaret = (std::min)(_engine.GetCaretPosition(), _deferredProjectedRawInput.size());
    _deferredProjectedCandidateActive = _candidateMode == CANDIDATE_ORIGINAL;
}

void TextService::_ApplyDeferredKeyProjection(const _KEYSTROKE_STATE &keyState, WCHAR wch, UINT code)
{
    _EnsureDeferredKeyProjection();
    DeferredShadowState shadow;
    shadow.imeOpen = _deferredProjectedImeOpen;
    shadow.japaneseMode = _deferredProjectedJapaneseMode;
    shadow.temporaryJapanesePolicy = _deferredProjectedTemporaryJapanesePolicy;
    shadow.punctuationOpen = _deferredProjectedPunctuationOpen;
    shadow.doubleSingleByteOpen = _deferredProjectedDoubleSingleByteOpen;
    shadow.inputLength = _deferredProjectedInputLength;
    shadow.rawInput = _deferredProjectedRawInput;
    shadow.caret = _deferredProjectedCaret;
    shadow.candidateActive = _deferredProjectedCandidateActive;
    ApplyDeferredKeyState(shadow, keyState, wch, code);
    if (keyState.Function == FUNCTION_CANCEL && !_wordForCreatingWord.empty())
    {
        shadow.projectionValid = false;
    }
    if (!shadow.projectionValid)
    {
        _deferredKeyProjectionValid = false;
        _deferredProjectedInputLength = 0;
        _deferredProjectedRawInput.clear();
        _deferredProjectedCaret = 0;
        _deferredProjectedCandidateActive = false;
        return;
    }
    _deferredProjectedImeOpen = shadow.imeOpen;
    _deferredProjectedJapaneseMode = shadow.japaneseMode;
    _deferredProjectedTemporaryJapanesePolicy = shadow.temporaryJapanesePolicy;
    _deferredProjectedPunctuationOpen = shadow.punctuationOpen;
    _deferredProjectedInputLength = shadow.inputLength;
    _deferredProjectedRawInput = std::move(shadow.rawInput);
    _deferredProjectedCaret = shadow.caret;
    _deferredProjectedCandidateActive = shadow.candidateActive;

    if (keyState.Function == FUNCTION_BACKSPACE && shadow.inputLength == 0)
    {
        _backspaceHoldArmed = true;
    }
}

void TextService::_ApplyDeferredPreservedKeyProjection(CompositionEngine::PreservedKey key)
{
    _EnsureDeferredKeyProjection();
    switch (_engine.GetPreservedKeyAction(key))
    {
    case CompositionEngine::PreservedKeyAction::ToggleImeMode:
        FanyUtils::RefreshPunctuationLockFromConfig();
        _deferredProjectedImeOpen = !_deferredProjectedImeOpen;
        _deferredProjectedPunctuationOpen = Global::ResolveFollowedPunctuationOpen(_deferredProjectedImeOpen) != FALSE;
        _deferredProjectedInputLength = 0;
        _deferredProjectedRawInput.clear();
        _deferredProjectedCaret = 0;
        _deferredProjectedCandidateActive = false;
        break;
    case CompositionEngine::PreservedKeyAction::ToggleDoubleSingleByteMode:
        _deferredProjectedDoubleSingleByteOpen = !_deferredProjectedDoubleSingleByteOpen;
        break;
    case CompositionEngine::PreservedKeyAction::TogglePunctuationMode:
        FanyUtils::RefreshPunctuationLockFromConfig();
        _deferredProjectedPunctuationOpen = Global::ResolvePunctuationOpen(!_deferredProjectedPunctuationOpen) != FALSE;
        break;
    default:
        break;
    }
}

bool TextService::_ClassifyDeferredKeyDown(UINT vk, bool repeat, WCHAR translatedWch, const UINT *modifiersDown,
                                           WCHAR *classifiedWch, UINT *classifiedCode, _KEYSTROKE_STATE *keyState)
{
    *classifiedWch = translatedWch;
    *classifiedCode = VKeyFromVKPacketAndWchar(vk, *classifiedWch);
    keyState->Category = CATEGORY_NONE;
    keyState->Function = FUNCTION_NONE;

    const UINT capturedModifiers = modifiersDown ? *modifiersDown : CaptureIpcModifiers();
    const bool projectedImeOpen = _deferredKeyProjectionValid ? _deferredProjectedImeOpen : _engine.GetIMEMode() != FALSE;
    if (projectedImeOpen && !_serverUnavailableFallbackActive && !_IsKeyboardDisabled() &&
        (IsJapaneseModeToggle(*classifiedCode, capturedModifiers) ||
         IsCharacterSetInputModeToggle(*classifiedCode, capturedModifiers)))
    {
        keyState->Category = CATEGORY_COMPOSING;
        keyState->Function = *classifiedCode == 'R' ? FUNCTION_LANGUAGE_SWITCH_MODE : FUNCTION_TOGGLE_CHARACTER_SET;
        return true;
    }
    if (projectedImeOpen && !_serverUnavailableFallbackActive && !_IsKeyboardDisabled() &&
        IsEnglishInputModeToggle(*classifiedCode, capturedModifiers))
    {
        keyState->Category = CATEGORY_COMPOSING;
        keyState->Function = FUNCTION_TOGGLE_ENGLISH_CANDIDATES;
        return true;
    }

    const bool projectedCandidateActive =
        _deferredKeyProjectionValid ? _deferredProjectedCandidateActive : (_candidateMode == CANDIDATE_ORIGINAL);
    const bool projectedInputActive =
        _deferredKeyProjectionValid ? _deferredProjectedInputLength > 0 : _engine.GetVirtualKeyLength() > 0;
    if (projectedImeOpen && !_IsKeyboardDisabled() &&
        ((projectedCandidateActive && (IsTranslationCommitShortcut(*classifiedCode, capturedModifiers) ||
                                       IsTranslationDigitShortcut(*classifiedCode, capturedModifiers))) ||
         (!_serverUnavailableFallbackActive && projectedInputActive &&
          IsPinyinCommitShortcut(*classifiedCode, capturedModifiers))))
    {
        keyState->Category = CATEGORY_CANDIDATE;
        keyState->Function = FUNCTION_SERVER_CANDIDATE_KEY;
        return true;
    }

    {
        const bool projectedCompositionActive =
            _deferredKeyProjectionValid ? (_deferredProjectedInputLength > 0 || _deferredProjectedCandidateActive)
                                        : (_engine.GetVirtualKeyLength() > 0 || _candidateMode != CANDIDATE_NONE);
        const KEYSTROKE_FUNCTION segmentEdit = SegmentEditFunction(*classifiedCode, capturedModifiers);
        if (segmentEdit != FUNCTION_NONE && !_IsKeyboardDisabled() &&
            (projectedCompositionActive || !_wordForCreatingWord.empty()))
        {
            keyState->Category = CATEGORY_COMPOSING;
            keyState->Function = segmentEdit;
            return true;
        }
    }
    if ((capturedModifiers & 0b00000110) != 0 || IsWinKeyDown() || IsBareModifierKey(*classifiedCode) ||
        _IsKeyboardDisabled())
    {
        return false;
    }

    DeferredShadowState shadow;
    if (_deferredKeyProjectionValid)
    {
        shadow.imeOpen = _deferredProjectedImeOpen;
        shadow.japaneseMode = _deferredProjectedJapaneseMode;
        shadow.temporaryJapanesePolicy = _deferredProjectedTemporaryJapanesePolicy;
        shadow.punctuationOpen = _deferredProjectedPunctuationOpen;
        shadow.doubleSingleByteOpen = _deferredProjectedDoubleSingleByteOpen;
        shadow.inputLength = _deferredProjectedInputLength;
        shadow.rawInput = _deferredProjectedRawInput;
        shadow.caret = _deferredProjectedCaret;
        shadow.candidateActive = _deferredProjectedCandidateActive;
    }
    else
    {
        shadow.imeOpen = _engine.GetIMEMode() != FALSE;
        shadow.japaneseMode = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
        shadow.temporaryJapanesePolicy = GetTemporaryJapanesePolicy();
        shadow.punctuationOpen = _engine.GetPunctuationMode() != FALSE;
        shadow.doubleSingleByteOpen = _engine.GetDoubleSingleByteMode() != FALSE;
        shadow.inputLength = (std::min)(static_cast<size_t>(MAX_PINYIN_LENGTH), _engine.GetVirtualKeyLength());
        shadow.rawInput = _engine.GetKeystrokeBuffer();
        shadow.caret = (std::min)(_engine.GetCaretPosition(), shadow.rawInput.size());
        shadow.candidateActive = _candidateMode == CANDIDATE_ORIGINAL;
    }

    shadow.temporaryJapanesePolicy = static_cast<FanyImeTemporaryJapanese::Policy>(
        (shadow.temporaryJapanesePolicy & FanyImeTemporaryJapanese::EnglishCandidates) |
        (GetTemporaryJapanesePolicy() &
         (FanyImeTemporaryJapanese::Allowed | FanyImeTemporaryJapanese::Reverse | FanyImeTemporaryJapanese::JisKana |
          FanyImeTemporaryJapanese::EditByKana)));

    const auto setKeyState = [keyState](KEYSTROKE_CATEGORY category, KEYSTROKE_FUNCTION function) {
        keyState->Category = category;
        keyState->Function = function;
        return true;
    };

    if (shadow.imeOpen && FanyImeTemporaryJapanese::RouteRomajiUnitEdit(
                              shadow.japaneseMode, shadow.temporaryJapanesePolicy, shadow.rawInput.data(),
                              shadow.rawInput.size(), shadow.caret, *classifiedCode, *classifiedWch, capturedModifiers))
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_ROMAJI_UNIT_EDIT);
    if (shadow.imeOpen &&
        ClassifyJisKana(*classifiedCode, _keyScanCode, capturedModifiers, shadow.japaneseMode,
                        shadow.temporaryJapanesePolicy, shadow.rawInput.data(), shadow.rawInput.size(), *classifiedWch))
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_JIS_KANA);

    if (vk == VK_BACK && _backspaceHoldArmed && repeat && shadow.inputLength == 0 && !shadow.candidateActive)
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_BACKSPACE);
    }

    if (shadow.imeOpen && !shadow.japaneseMode &&
        CompositionEngine::IsDirectHelpcodeEndTriggerRewriteKey(*classifiedCode, *classifiedWch, shadow.rawInput.data(),
                                                                shadow.rawInput.size(), shadow.caret))
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_SERVER_COMPOSITION_REWRITE);
    }

    // 二三候选的 ; '，与同步路径的 IsCandidateSlotCharacterKey 同一条规则，按影子状态算：日语模式下照旧，英文候选模式里
    // 单引号仍是输入。生效时单引号不再是手动隔音符；分号让给下面的 ing 韵母和辅助码引导键。
    const bool candidateSlotCharacterKey =
        shadow.imeOpen &&
        FanyImeCandidateSelectKeys::IsEnabledCharacterKey(Global::CandidateSelectKeys.load(std::memory_order_relaxed),
                                                          *classifiedCode, *classifiedWch) &&
        !FanyImeTemporaryJapanese::IsMode(shadow.japaneseMode, shadow.temporaryJapanesePolicy, shadow.rawInput.data(),
                                          shadow.rawInput.size()) &&
        !(*classifiedCode == VK_OEM_7 &&
          (shadow.temporaryJapanesePolicy & FanyImeTemporaryJapanese::EnglishCandidates) != 0);

    _KEYSTROKE_STATE inputState{};
    WCHAR inputWch = *classifiedWch;
    bool isInputKey = false;
    if (shadow.imeOpen)
    {
        isInputKey = _engine.IsVirtualKeyNeedForFreshComposition(*classifiedCode, &inputWch, &inputState) != FALSE;
        if (*classifiedCode == VK_OEM_MINUS && *classifiedWch == L'-')
        {
            isInputKey = ClassifyJapaneseKey(*classifiedCode, *classifiedWch, capturedModifiers, shadow.japaneseMode,
                                             shadow.temporaryJapanesePolicy, shadow.rawInput.data(),
                                             shadow.rawInput.size(), shadow.inputLength > 0)
                             .Function == FUNCTION_INPUT;
        }
        if (!isInputKey && shadow.inputLength > 0 &&
            ((*classifiedWch == L'\'' && !candidateSlotCharacterKey) ||
             (_engine.IsWildcard() && CompositionEngine::IsWildcardChar(*classifiedWch))))
        {
            isInputKey = true;
        }
        if (!isInputKey && !shadow.japaneseMode && Global::MicrosoftShuangpinEnabled.load(std::memory_order_relaxed) &&
            !Global::DirectHelpcodeEnabled.load(std::memory_order_relaxed) && *classifiedCode == VK_OEM_1 &&
            *classifiedWch == L';' && !shadow.rawInput.empty())
        {
            isInputKey = FanyImeMidSentenceHelpcode::AcceptsSemicolonFinalAt(
                shadow.rawInput.data(), shadow.rawInput.size(), (std::min)(shadow.caret, shadow.rawInput.size()),
                {Global::MidSentenceHelpcodeUppercaseEnabled.load(std::memory_order_relaxed),
                 (Global::EndHelpcodeTriggers.load(std::memory_order_relaxed) & FanyImeEndHelpcode::kUppercase) != 0});
        }
        if (!isInputKey && !shadow.japaneseMode)
        {
            isInputKey = CompositionEngine::IsMidSentenceHelpcodeTriggerKey(
                *classifiedCode, *classifiedWch, shadow.rawInput.data(), shadow.rawInput.size(), shadow.caret);
        }
        if (!isInputKey && !shadow.japaneseMode)
        {
            isInputKey = CompositionEngine::IsDirectHelpcodeInputKey(*classifiedCode, *classifiedWch,
                                                                     shadow.rawInput.data(), shadow.rawInput.size(),
                                                                     shadow.caret);
        }
        if (!isInputKey && !shadow.japaneseMode)
        {
            isInputKey = CompositionEngine::IsDateTimeInputKey(*classifiedCode, *classifiedWch, shadow.rawInput.data(),
                                                               shadow.rawInput.size(), shadow.caret);
        }
        // V 模式列着候选时，字母是选词键而不是输入：否则上面那个空组合判定会把它当字母输入。
        if (isInputKey && shadow.candidateActive &&
            CompositionEngine::IsVModeSelectionLetterKey(*classifiedCode, shadow.rawInput.data(),
                                                         shadow.rawInput.size()))
        {
            isInputKey = false;
        }
        if (!isInputKey && !shadow.japaneseMode)
        {
            isInputKey = CompositionEngine::IsVModeInputKey(*classifiedWch, shadow.rawInput.data(),
                                                            shadow.rawInput.size(), shadow.caret);
        }
        const bool inputInProgress = shadow.inputLength != 0 || shadow.candidateActive ||
                                     !_wordForCreatingWord.empty() ||
                                     (!_deferredKeyProjectionValid && (_composing || _candidateMode != CANDIDATE_NONE));
        if (ShouldPassCapsLockAlphabet((KeyboardState::Current().GetKeyState(VK_CAPITAL) & 0x0001) != 0,
                                       inputInProgress, *classifiedCode, *classifiedWch))
        {
            isInputKey = false;
        }
    }

    if (shadow.imeOpen &&
        (FanyImeTemporaryJapanese::RouteScriptKey(
             SupportsJapaneseScriptKeys(), shadow.japaneseMode, shadow.temporaryJapanesePolicy, shadow.rawInput.data(),
             shadow.rawInput.size(), *classifiedCode, capturedModifiers) ||
         (SupportsJapaneseStandaloneMarks() &&
          FanyImeTemporaryJapanese::RouteStandaloneMark(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                        shadow.rawInput.data(), shadow.rawInput.size(), *classifiedCode,
                                                        *classifiedWch, capturedModifiers)) ||
         FanyImeTemporaryJapanese::RouteCandidateKey(
             SupportsJapaneseCandidateKeys(), shadow.japaneseMode, shadow.temporaryJapanesePolicy,
             shadow.rawInput.data(), shadow.rawInput.size(), *classifiedCode, *classifiedWch, capturedModifiers)))
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
    const auto japaneseKey = ClassifyJapaneseKey(*classifiedCode, *classifiedWch, capturedModifiers,
                                                 shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                 shadow.rawInput.data(), shadow.rawInput.size(), shadow.inputLength > 0);
    const bool japaneseKeyMode = FanyImeTemporaryJapanese::IsMode(shadow.japaneseMode, shadow.temporaryJapanesePolicy,
                                                                  shadow.rawInput.data(), shadow.rawInput.size());
    if (isInputKey &&
        (japaneseKey.Function == FUNCTION_INPUT ||
         (japaneseKeyMode && shadow.inputLength > 0 && *classifiedCode == VK_OEM_7 && *classifiedWch == L'\'')))
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_INPUT);
    if (shadow.candidateActive && isInputKey)
    {
        return setKeyState(CATEGORY_CANDIDATE, FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT);
    }
    if (!shadow.candidateActive && isInputKey)
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_INPUT);
    }

    if (shadow.imeOpen && shadow.inputLength > 0)
    {
        const bool candidateKey = shadow.candidateActive;
        switch (*classifiedCode)
        {
        case VK_BACK:
            return candidateKey ? setKeyState(CATEGORY_CANDIDATE, FUNCTION_CANCEL)
                                : setKeyState(CATEGORY_COMPOSING, FUNCTION_BACKSPACE);
        case VK_DELETE:
            return candidateKey ? setKeyState(CATEGORY_CANDIDATE, FUNCTION_CANCEL)
                                : setKeyState(CATEGORY_COMPOSING, FUNCTION_DELETE);
        case VK_SPACE:
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_CONVERT);
        case VK_RETURN:
            return candidateKey || CompositionEngine::IsVModeComposition(shadow.rawInput.data(), shadow.rawInput.size())
                       ? setKeyState(CATEGORY_CANDIDATE, FUNCTION_FINALIZE_CANDIDATELIST)
                       : setKeyState(CATEGORY_CANDIDATE, FUNCTION_FINALIZE_CANDIDATELISTForVKReturn);
        case VK_ESCAPE:
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_CANCEL);
        case VK_LEFT:
            return setKeyState(CATEGORY_COMPOSING, candidateKey && UsesHorizontalArrowSelection()
                                                       ? FUNCTION_MOVE_LEFT_CANDIDATE
                                                       : FUNCTION_MOVE_LEFT);
        case VK_RIGHT:
            return setKeyState(CATEGORY_COMPOSING, candidateKey && UsesHorizontalArrowSelection()
                                                       ? FUNCTION_MOVE_RIGHT_CANDIDATE
                                                       : FUNCTION_MOVE_RIGHT);
        case VK_HOME:
            return setKeyState(CATEGORY_COMPOSING, FUNCTION_MOVE_HOME);
        case VK_END:
            return setKeyState(CATEGORY_COMPOSING, FUNCTION_MOVE_END);
        case VK_OEM_MINUS:
        case VK_OEM_PLUS:
            if (japaneseKeyMode)
            {
                return setKeyState(japaneseKey.Category, japaneseKey.Function);
            }
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
        case VK_OEM_COMMA:
        case VK_OEM_PERIOD:
        case VK_OEM_4:
        case VK_OEM_6:
        case VK_TAB:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_UP:
        case VK_DOWN:
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
        default:
            break;
        }

        // V 模式的字母选词（a 是第一个候选），与同步路径同序。
        if (shadow.candidateActive && CompositionEngine::IsVModeSelectionLetterKey(
                                          *classifiedCode, shadow.rawInput.data(), shadow.rawInput.size()))
        {
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SELECT_BY_NUMBER);
        }
        // 二三候选的 ; '：与同步路径一样排在标点顶高亮候选之前。
        if (candidateSlotCharacterKey)
        {
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SELECT_BY_NUMBER);
        }
        if (FanyImeCandidateDigitKey::IsCandidateDigitKey(*classifiedCode))
        {
            return setKeyState(CATEGORY_CANDIDATE, FUNCTION_SELECT_BY_NUMBER);
        }
        if (Global::CommitWithHighlightedCandPunc.count(*classifiedWch) > 0 ||
            (shadow.punctuationOpen && _engine.IsPunctuation(*classifiedWch)))
        {
            return setKeyState(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
        }
        return false;
    }

    if (shadow.punctuationOpen && *classifiedCode != VK_DIVIDE && _engine.IsPunctuation(*classifiedWch))
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
    }
    if (shadow.doubleSingleByteOpen && _engine.IsDoubleSingleByte(*classifiedWch))
    {
        return setKeyState(CATEGORY_COMPOSING, FUNCTION_DOUBLE_SINGLE_BYTE);
    }
    // macOS：IMK 的回复是异步的，中文状态下也可能有选词还在路上。这时直接放行的数字等可打印键会越过候选先进文档，
    // 所以同样排队按原文补写。只剩焦点握手未完成时没有待上屏的文本，照旧交给宿主。
    const bool textPending = _hasDeferredKeyInFlight || !_deferredKeyDowns.empty();
    if ((!shadow.imeOpen || textPending) && *classifiedWch != L'\0' &&
        std::iswprint(static_cast<wint_t>(*classifiedWch)) != 0)
    {
        // A queued Shift may make this future key English: replay it as application text.
        return true;
    }
    return false;
}

bool TextService::_QueueDeferredKeyDown(UINT vk, bool repeat, WCHAR translatedWch, UINT modifiersDown,
                                        const _KEYSTROKE_STATE &keyState, bool scheduleDrain)
{
    if ((keyState.Function == FUNCTION_TOGGLE_CHARACTER_SET ||
         keyState.Function == FUNCTION_TOGGLE_ENGLISH_CANDIDATES) &&
        repeat)
        return true;
    if (!_DeferredKeyQueueHasCapacity())
    {
        return false;
    }
    DeferredKeyDown key;
    key.kind = keyState.Category == CATEGORY_NONE && keyState.Function == FUNCTION_NONE
                   ? DeferredKeyDown::Kind::ApplicationText
                   : DeferredKeyDown::Kind::KeyDown;
    key.vk = vk;
    key.repeat = repeat;
    key.translatedWch = translatedWch;
    key.modifiersDown = modifiersDown;
    key.keyState = keyState;
    key.focusGeneration = _deferredKeyFocusGeneration;
    key.queuedAt = std::chrono::steady_clock::now();
    _deferredKeyDowns.push_back(key);
    if (key.kind == DeferredKeyDown::Kind::KeyDown)
    {
        _ApplyDeferredKeyProjection(keyState, translatedWch, VKeyFromVKPacketAndWchar(vk, translatedWch));
    }
    else
    {
        _EnsureDeferredKeyProjection();
    }
    if (scheduleDrain)
    {
        _ScheduleDeferredKeyDownDrain();
    }
    return true;
}

bool TextService::_QueueDeferredPreservedKey(CompositionEngine::PreservedKey preservedKey)
{
    if (!_DeferredKeyQueueHasCapacity())
    {
        return false;
    }
    DeferredKeyDown key;
    key.kind = DeferredKeyDown::Kind::PreservedKey;
    key.preservedKey = preservedKey;
    key.focusGeneration = _deferredKeyFocusGeneration;
    key.queuedAt = std::chrono::steady_clock::now();
    _deferredKeyDowns.push_back(key);
    _ApplyDeferredPreservedKeyProjection(preservedKey);
    _ScheduleDeferredKeyDownDrain();
    return true;
}

void TextService::_ClearDeferredKeyDowns()
{
    _deferredKeyDrainPosted = false;
    if (++_deferredKeyFocusGeneration == 0)
    {
        ++_deferredKeyFocusGeneration;
    }
    _deferredKeyDowns.clear();
    _hasDeferredKeyInFlight = false;
    _deferredKeyReplayToken = 0;
    _deferredKeyInFlight = {};
    _pagingHelpcodeHint = false;
    _deferredKeyProjectionValid = false;
    _deferredProjectedImeOpen = false;
    _deferredProjectedJapaneseMode = false;
    _deferredProjectedTemporaryJapanesePolicy = 0;
    _deferredProjectedPunctuationOpen = false;
    _deferredProjectedDoubleSingleByteOpen = false;
    _deferredProjectedInputLength = 0;
    _deferredProjectedRawInput.clear();
    _deferredProjectedCaret = 0;
    _deferredProjectedCandidateActive = false;
    _shiftHotkeyArmed = false;
    _ctrlHotkeyArmed = false;
    _backspaceHoldArmed = false;
    // 排队等回复的键属于同一批，丢掉（它们的回复读不到了，结算时直接忽略）。
    for (auto &entry : _pendingKeyRequests)
    {
        entry.second.deferredReplayToken = 0;
    }
}

void TextService::_ArmEmptyDeferredProjection()
{
    _deferredKeyProjectionValid = false;
    _EnsureDeferredKeyProjection();
    _deferredProjectedInputLength = 0;
    _deferredProjectedRawInput.clear();
    _deferredProjectedCaret = 0;
    _deferredProjectedCandidateActive = false;
}

void TextService::_ReleaseIdleDeferredProjection()
{
    if (!_deferredKeyProjectionValid || !_deferredKeyDowns.empty() || _hasDeferredKeyInFlight ||
        _localSessionResetPending)
    {
        return;
    }
    _deferredKeyProjectionValid = false;
    _deferredProjectedInputLength = 0;
    _deferredProjectedRawInput.clear();
    _deferredProjectedCaret = 0;
    _deferredProjectedCandidateActive = false;
}

void TextService::_CompleteDeferredKeyReplay(std::uint64_t replayToken)
{
    if (replayToken == 0 || !_hasDeferredKeyInFlight || _deferredKeyReplayToken != replayToken)
    {
        return;
    }
    if (_deferredKeyDowns.empty())
    {
        _deferredKeyProjectionValid = false;
        _deferredProjectedInputLength = 0;
        _deferredProjectedRawInput.clear();
        _deferredProjectedCaret = 0;
        _deferredProjectedCandidateActive = false;
    }
    _deferredKeyInFlight = {};
    _hasDeferredKeyInFlight = false;
    _deferredKeyReplayToken = 0;
    _ScheduleDeferredKeyDownDrain();
}

void TextService::_FailDeferredKey(std::uint64_t replayToken, DeferredKeyFailureReason reason)
{
    if (replayToken == 0 || !_hasDeferredKeyInFlight || _deferredKeyReplayToken != replayToken)
    {
        return;
    }
    DeferredKeyFailureKind kind = ResolveDeferredKeyFailure(
        reason, _serverUnavailableFallbackActive, _deferredKeyInFlight.keyState.Function == FUNCTION_LANGUAGE_SWITCH_MODE);
    if (_deferredKeyInFlight.focusGeneration != _deferredKeyFocusGeneration)
    {
        kind = DeferredKeyFailureKind::Stale;
    }
    TIP_LOG(L"deferred-key-dropped kind={} reason={}", static_cast<int>(kind), static_cast<int>(reason));
    if (kind == DeferredKeyFailureKind::Stale)
    {
        _CompleteDeferredKeyReplay(replayToken);
        return;
    }
    _ResetSessionAfterFailure(kind);
}

void TextService::_ScheduleDeferredKeyDownDrain()
{
    if (!_deferredKeyDowns.empty() && !_hasDeferredKeyInFlight && !_deferredKeyDrainPosted)
    {
        _deferredKeyDrainPosted = true;
        std::weak_ptr<bool> alive = _alive;
        msime::mac::PostToMainThread([this, alive]() {
            const auto guard = alive.lock();
            if (!guard || !*guard)
                return;
            BindScope bind(this);
            _DrainOneDeferredKeyDown();
        });
    }
}

void TextService::_DrainOneDeferredKeyDown()
{
    _deferredKeyDrainPosted = false;
    if (_hasDeferredKeyInFlight || _deferredKeyDowns.empty() || !_activated)
    {
        return;
    }
    if (_localSessionResetPending)
    {
        return;
    }
    if (!_serverUnavailableFallbackActive && !_EnsureFocusSessionActivated())
    {
        // 参考实现：建不起焦点会话就进离线车道。进程内 server 总在：等握手 / FocusSessionReady 到达
        // （它们会再排一次排空）。服务没在跑时才走离线车道，免得吞掉已经吃掉的键。
        if (FanyImeInproc::IsServerThreadRunning() && _clientId != 0)
        {
            return;
        }
        _serverUnavailableFallbackActive = true;
    }

    _deferredKeyInFlight = _deferredKeyDowns.front();
    _deferredKeyDowns.pop_front();
    _hasDeferredKeyInFlight = true;
    do
    {
        _deferredKeyReplayToken = ++_nextDeferredKeyReplayToken;
    } while (_deferredKeyReplayToken == 0);

    DeferredKeyDown key = _deferredKeyInFlight;
    const std::uint64_t replayToken = _deferredKeyReplayToken;
    if (key.focusGeneration != _deferredKeyFocusGeneration)
    {
        _ClearDeferredKeyDowns();
        return;
    }

    BOOL eaten = FALSE;
    if (key.kind == DeferredKeyDown::Kind::ApplicationText)
    {
        (void)_HandleDeferredApplicationText(key.translatedWch);
        _CompleteDeferredKeyReplay(replayToken);
        return;
    }
    if (key.kind == DeferredKeyDown::Kind::PreservedKey)
    {
        const auto preservedAction = _engine.GetPreservedKeyAction(key.preservedKey);
        const bool awaitsEditSession = preservedAction == CompositionEngine::PreservedKeyAction::ToggleImeMode;
        _DispatchPreservedKey(key.preservedKey, &eaten, key.focusGeneration, true, replayToken);
        if ((!awaitsEditSession || !eaten) && _deferredKeyReplayToken == replayToken)
        {
            _CompleteDeferredKeyReplay(replayToken);
        }
        return;
    }

    if (_serverUnavailableFallbackActive)
    {
        _KEYSTROKE_STATE offlineState = key.keyState;
        if (offlineState.Function == FUNCTION_TOGGLE_ENGLISH_CANDIDATES)
            offlineState.Function = FUNCTION_CANCEL;
        if (offlineState.Function == FUNCTION_LANGUAGE_SWITCH_MODE)
        {
            _FailDeferredKey(replayToken, DeferredKeyFailureReason::HostEditRejected);
            return;
        }
        if (offlineState.Function == FUNCTION_TOGGLE_CHARACTER_SET)
        {
            _CompleteDeferredKeyReplay(replayToken);
            return;
        }
        offlineState.Category = CATEGORY_COMPOSING;
        switch (offlineState.Function)
        {
        case FUNCTION_CONVERT:
        case FUNCTION_FINALIZE_CANDIDATELIST:
        case FUNCTION_FINALIZE_CANDIDATELISTForVKReturn:
        case FUNCTION_SELECT_BY_NUMBER:
        case FUNCTION_SERVER_CANDIDATE_KEY:
            offlineState.Function = FUNCTION_FINALIZE_TEXTSTORE;
            break;
        case FUNCTION_SERVER_COMPOSITION_REWRITE:
            offlineState.Function = key.vk == VK_BACK ? FUNCTION_BACKSPACE : FUNCTION_FINALIZE_TEXTSTORE;
            break;
        case FUNCTION_MOVE_PAGE_UP:
        case FUNCTION_MOVE_PAGE_DOWN:
        case FUNCTION_MOVE_PAGE_TOP:
        case FUNCTION_MOVE_PAGE_BOTTOM:
            _CompleteDeferredKeyReplay(replayToken);
            return;
        default:
            break;
        }
        _InvokeKeyHandler(key.vk, key.translatedWch, offlineState, FANY_IME_NO_REQUEST_ID, {}, replayToken);
        if (!_composing)
        {
            _serverUnavailableFallbackActive = false;
        }
        return;
    }

    const KeyDownDispatchResult result =
        _DispatchKeyDown(key.vk, key.repeat, key.translatedWch, &key.modifiersDown, &key.keyState, false,
                         key.focusGeneration, replayToken, &eaten);
    if (result == KeyDownDispatchResult::Superseded)
    {
        _FailDeferredKey(replayToken, SupersededReason());
        return;
    }
    if (result == KeyDownDispatchResult::TransportFailed)
    {
        _FailDeferredKey(replayToken, DeferredKeyFailureReason::TransportBroken);
        return;
    }
    if (result == KeyDownDispatchResult::Complete && _deferredKeyReplayToken == replayToken)
    {
        _CompleteDeferredKeyReplay(replayToken);
    }
}

// ---------------------------------------------------------------------------------------------------
// 等待 server 处理完的键（WM_Async* / _PollCommitReply）
// ---------------------------------------------------------------------------------------------------

void TextService::_AwaitKeyRequest(PendingKeyRequest request)
{
    const std::uint64_t requestId = request.requestId;
    request.timerGeneration = ++_pendingTimerGeneration;
    const std::uint64_t generation = request.timerGeneration;
    _pendingKeyRequests[requestId] = std::move(request);
    std::weak_ptr<bool> alive = _alive;
    msime::mac::PostToMainThreadAfter(kSettlementFallbackMs, [this, alive, requestId, generation]() {
        const auto guard = alive.lock();
        if (!guard || !*guard)
            return;
        const auto pending = _pendingKeyRequests.find(requestId);
        if (pending == _pendingKeyRequests.end() || pending->second.timerGeneration != generation)
            return;
        BindScope bind(this);
        TIP_LOG(L"request {} not settled within {}ms", requestId, kSettlementFallbackMs);
        PendingKeyRequest request = std::move(pending->second);
        _pendingKeyRequests.erase(pending);
        _RunPendingKeyRequest(std::move(request));
    });
}

void TextService::_ClearPendingKeyRequests()
{
    for (auto &entry : _pendingKeyRequests)
    {
        if (entry.second.deferredReplayToken != 0)
        {
            const std::uint64_t token = entry.second.deferredReplayToken;
            entry.second.deferredReplayToken = 0;
            if (_hasDeferredKeyInFlight && _deferredKeyReplayToken == token)
            {
                _CompleteDeferredKeyReplay(token);
            }
        }
    }
    _pendingKeyRequests.clear();
}

void TextService::_RunPendingKeyRequest(PendingKeyRequest request)
{
    if (request.deferredReplayToken != 0 &&
        (!_hasDeferredKeyInFlight || _deferredKeyReplayToken != request.deferredReplayToken))
    {
        // 这个键所在的队列已经被清掉（焦点变化、重置）。
        _pendingReplies.erase(request.requestId);
        return;
    }
    if (!_IsFocusSessionCurrent(request.focusToken) || !_IsCompositionEpochCurrent(request.compositionEpoch))
    {
        // _FailSupersededAsyncKeyRequest
        _pendingReplies.erase(request.requestId);
        if (request.deferredReplayToken != 0)
        {
            _FailDeferredKey(request.deferredReplayToken, DeferredKeyFailureReason::Superseded);
        }
        return;
    }
    switch (request.kind)
    {
    case PendingKeyRequest::Kind::KeyHandler:
        _InvokeKeyHandler(request.code, request.wch, request.keyState, request.requestId, request.prefetchedText,
                          request.deferredReplayToken);
        break;
    case PendingKeyRequest::Kind::FinalizeCandidate:
    case PendingKeyRequest::Kind::NumberCommit:
        _RunFinalizeCandidate(request);
        break;
    case PendingKeyRequest::Kind::PunctuationCommit:
        _RunPunctuationCommit(request);
        break;
    case PendingKeyRequest::Kind::ServerCandidateKey:
        _RunServerCandidateKey(request);
        break;
    case PendingKeyRequest::Kind::LanguageSwitchMode:
        _RunLanguageSwitchMode(request);
        break;
    }
}

// WM_AsyncFinalizeCandidate / WM_AsyncNumberCandidateCommit
void TextService::_RunFinalizeCandidate(PendingKeyRequest &request)
{
    _KEYSTROKE_STATE keyState{};
    keyState.Category = CATEGORY_CANDIDATE;
    keyState.Function =
        request.kind == PendingKeyRequest::Kind::NumberCommit ? FUNCTION_SELECT_BY_NUMBER : request.keyState.Function;
    _InvokeKeyHandler(request.code, request.wch, keyState, request.requestId, {}, request.deferredReplayToken);
}

// WM_AsyncPunctuationCommit
void TextService::_RunPunctuationCommit(PendingKeyRequest &request)
{
    _KEYSTROKE_STATE keyState{};
    keyState.Category = CATEGORY_COMPOSING;
    keyState.Function = FUNCTION_PUNCTUATION;
    _InvokeKeyHandler(request.code, request.wch, keyState, request.requestId, std::move(request.prefetchedText),
                      request.deferredReplayToken);
}

// WM_AsyncServerCandidateKey
void TextService::_RunServerCandidateKey(PendingKeyRequest &request)
{
    const UINT code = request.code;
    const WCHAR wch = request.wch;
    const bool navigationOnly = IsCandidateNavigationOnlyKey(code);
    const ServerReply reply = navigationOnly ? _TryReadReply(request.requestId) : _TryReadCommitReply(request.requestId);
    if (reply.msgType == FanyImeReplyType::TransportUnavailable)
    {
        if (request.deferredReplayToken != 0)
            _FailDeferredKey(request.deferredReplayToken, DeferredKeyFailureReason::DeliveryAmbiguous);
        else
            _ResetSessionAfterFailure(DeferredKeyFailureKind::Transport);
        return;
    }
    if (reply.msgType == FanyImeReplyType::CompositionRestored)
    {
        _KEYSTROKE_STATE state{};
        state.Category = CATEGORY_COMPOSING;
        state.Function = FUNCTION_APPLY_COMPOSITION_RESTORE;
        _InvokeKeyHandler(code, wch, state, request.requestId, reply.text, request.deferredReplayToken);
        return;
    }
    if (navigationOnly)
    {
        _CompleteDeferredKeyReplay(request.deferredReplayToken);
        return;
    }
    if (reply.msgType == FanyImeReplyType::CommitExactText)
    {
        PendingKeyRequest punctuation = request;
        punctuation.kind = PendingKeyRequest::Kind::PunctuationCommit;
        punctuation.prefetchedText = reply.text;
        _RunPunctuationCommit(punctuation);
    }
    else if (reply.msgType == FanyImeReplyType::Normal || reply.msgType == FanyImeReplyType::NormalVerbatim)
    {
        if (wch == 0)
        {
            _CompleteDeferredKeyReplay(request.deferredReplayToken);
            return;
        }
        std::wstring commitText = reply.text;
        if (code == VK_DECIMAL)
        {
            commitText.append(L".");
        }
        else
        {
            const WCHAR preceding = commitText.empty() ? 0 : commitText.back();
            commitText.append(_ResolveSmartPunctuation(wch, preceding));
        }
        PendingKeyRequest punctuation = request;
        punctuation.kind = PendingKeyRequest::Kind::PunctuationCommit;
        punctuation.prefetchedText = std::move(commitText);
        _RunPunctuationCommit(punctuation);
    }
    else
    {
        _CompleteDeferredKeyReplay(request.deferredReplayToken);
    }
}

// WM_AsyncCycleInputMode
void TextService::_RunLanguageSwitchMode(PendingKeyRequest &request)
{
    const ServerReply reply = _TryReadCommitReply(request.requestId);
    if (reply.msgType != FanyImeReplyType::LanguageSwitchDestination)
    {
        if (request.deferredReplayToken != 0)
            _FailDeferredKey(request.deferredReplayToken, DeferredKeyFailureReason::DeliveryAmbiguous);
        else
            _ResetSessionAfterFailure(DeferredKeyFailureKind::Transport);
        return;
    }
    _KEYSTROKE_STATE keyState{};
    keyState.Category = CATEGORY_COMPOSING;
    keyState.Function = FUNCTION_LANGUAGE_SWITCH_MODE;
    _InvokeKeyHandler(request.code, request.wch, keyState, request.requestId, reply.text, request.deferredReplayToken);
}

// ---------------------------------------------------------------------------------------------------
// _InvokeKeyHandler + CKeyHandlerEditSession::DoEditSession 的完成记账
// ---------------------------------------------------------------------------------------------------

HRESULT TextService::_InvokeKeyHandler(UINT code, WCHAR wch, _KEYSTROKE_STATE keyState, std::uint64_t requestId,
                                       std::wstring prefetchedText, std::uint64_t deferredReplayToken)
{
    if (_client == nullptr)
    {
        if (deferredReplayToken != 0)
        {
            _FailDeferredKey(deferredReplayToken, DeferredKeyFailureReason::EditSessionRequestFailed);
        }
        return E_FAIL;
    }
    const HRESULT hResult = _KeyStateHandler(keyState.Category, keyState.Function, code, wch, requestId, prefetchedText);
    _FlushMarkedText();
    if (deferredReplayToken != 0)
    {
        if (hResult == S_OK)
        {
            _CompleteDeferredKeyReplay(deferredReplayToken);
        }
        else
        {
            _FailDeferredKey(deferredReplayToken,
                             ClassifyEditSessionFailure(false, hResult == kHrCommitReplyAmbiguous,
                                                        hResult == kHrTransportBroken,
                                                        hResult == kHrProjectionInvalidated));
        }
    }
    return hResult;
}
