// 参考实现 CompositionProcessorEngine.cpp、_KeyClassify.cpp、_Modes.cpp、_PreservedKeys.cpp 的移植。
// 判断逻辑逐行保留；TSF compartment / 语言栏 / edit session 相关的部分换成本类的成员与 Host 回调。
#include "composition_engine.h"
#include "character_width_follows_language.h"
#include "engine/contracts/candidate_digit_key.h"

#include <algorithm>

#include "key_input.h"
#include "key_policies.h"
#include "tip_config.h"
#include "tip_globals.h"
#include "tip_session.h"
#include "config/ime_config.h"
#include "engine/contracts/candidate_select_keys.h"
#include "engine/contracts/date_time_input.h"
#include "engine/contracts/direct_helpcode.h"
#include "engine/contracts/enumeration_comma.h"
#include "engine/contracts/mid_sentence_helpcode.h"
#include "engine/contracts/v_mode_input.h"
#include "engine/contracts/windows_ipc.h"

namespace
{
// 解析按键缓冲时哪种大写字母开段：句中辅助码或末尾辅助码（间接）的大写触发，Server 只会让其中一个生效。
FanyImeMidSentenceHelpcode::UppercaseTriggers HelpcodeUppercaseTriggers()
{
    return {Global::MidSentenceHelpcodeUppercaseEnabled.load(std::memory_order_relaxed),
            (Global::EndHelpcodeTriggers.load(std::memory_order_relaxed) & FanyImeEndHelpcode::kUppercase) != 0};
}

// 微软/搜狗/紫光双拼的 ';' 是 ing 韵母：光标前这一节（最后一个 ' 之后）是奇数键时它是编码键。
bool IsMicrosoftShuangpinIngKeyAt(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length, size_t caret)
{
    if (!Global::MicrosoftShuangpinEnabled.load(std::memory_order_relaxed) || uCode != VK_OEM_1 || wch != L';' ||
        buffer == nullptr || length == 0)
    {
        return false;
    }
    caret = (std::min)(caret, length);
    // 直接辅助码的辅码会打乱奇偶，改成只看前一个键是不是字母。
    if (Global::DirectHelpcodeEnabled.load(std::memory_order_relaxed))
    {
        return FanyImeDirectHelpcode::AcceptsSemicolonFinalAt(buffer, length, caret);
    }
    return FanyImeMidSentenceHelpcode::AcceptsSemicolonFinalAt(buffer, length, caret, HelpcodeUppercaseTriggers());
}

// 双拼直接辅助码的 /：四码（两键音节 + 两位辅码）后面的终止键是编码键。
bool IsDirectHelpcodeSlashKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length, size_t caret)
{
    return uCode == VK_OEM_2 && wch == L'/' && Global::DirectHelpcodeEnabled.load(std::memory_order_relaxed) &&
           Global::DirectHelpcodeSlashEnabled.load(std::memory_order_relaxed) && buffer != nullptr && length > 0 &&
           FanyImeDirectHelpcode::AcceptsSlashAt(buffer, length, (std::min)(caret, length));
}

// 双拼句中辅助码的触发键（反引号，或设置里勾了的分号）。
bool IsMidSentenceHelpcodeMarkerKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length, size_t caret)
{
    const bool backtick =
        uCode == VK_OEM_3 && wch == L'`' && Global::MidSentenceHelpcodeEnabled.load(std::memory_order_relaxed);
    const bool semicolon = uCode == VK_OEM_1 && wch == L';' &&
                           Global::MidSentenceHelpcodeSemicolonEnabled.load(std::memory_order_relaxed) &&
                           !IsMicrosoftShuangpinIngKeyAt(uCode, wch, buffer, length, caret);
    return (backtick || semicolon) && buffer != nullptr && length > 0 &&
           FanyImeMidSentenceHelpcode::AcceptsMarkerAt(buffer, length, (std::min)(caret, length),
                                                       HelpcodeUppercaseTriggers());
}

// 双拼末尾辅助码（间接）的触发键。
bool IsEndHelpcodeMarkerKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length, size_t caret)
{
    const unsigned triggers = Global::EndHelpcodeTriggers.load(std::memory_order_relaxed);
    const bool backtick = uCode == VK_OEM_3 && wch == L'`' && (triggers & FanyImeEndHelpcode::kBacktick) != 0;
    const bool semicolon = uCode == VK_OEM_1 && wch == L';' && (triggers & FanyImeEndHelpcode::kSemicolon) != 0 &&
                           !IsMicrosoftShuangpinIngKeyAt(uCode, wch, buffer, length, caret);
    return (backtick || semicolon) && buffer != nullptr && length > 0 &&
           FanyImeMidSentenceHelpcode::AcceptsEndMarkerAt(buffer, length, (std::min)(caret, length),
                                                          HelpcodeUppercaseTriggers());
}

bool IsJapaneseKeyMode(const WCHAR *raw, size_t length)
{
    return FanyImeTemporaryJapanese::IsMode(Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed),
                                            GetTemporaryJapanesePolicy(), raw, length);
}

// 直接辅助码下用引导键进入末尾辅助码：输入末尾形状合适的引导键，以及删掉它留下的末尾段开头的退格。
bool IsDirectHelpcodeEndTriggerRewriteKeyAt(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length, size_t caret)
{
    if (buffer == nullptr || length == 0 || !UsesDirectHelpcodeEndTrigger() || IsJapaneseKeyMode(buffer, length))
    {
        return false;
    }
    const size_t at = (std::min)(caret, length);
    if (uCode == VK_BACK)
    {
        return FanyImeDirectHelpcode::IsEndTriggerBackspaceAt(buffer, length, at);
    }
    const unsigned keys = Global::DirectHelpcodeEndTriggerKeys.load(std::memory_order_relaxed);
    const bool backtick = uCode == VK_OEM_3 && wch == L'`' && (keys & FanyImeEndHelpcode::kBacktick) != 0;
    const bool semicolon = uCode == VK_OEM_1 && wch == L';' && (keys & FanyImeEndHelpcode::kSemicolon) != 0 &&
                           !IsMicrosoftShuangpinIngKeyAt(uCode, wch, buffer, length, caret);
    return (backtick || semicolon) && FanyImeDirectHelpcode::AcceptsEndTriggerAt(buffer, length, at);
}

bool IsJapaneseLongVowelKey(UINT uCode, WCHAR wch, const WCHAR *raw, size_t length)
{
    return ClassifyJapaneseKey(uCode, wch, 0, Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed),
                               GetTemporaryJapanesePolicy(), raw, length, true)
               .Function == FUNCTION_INPUT;
}

// '_' '=' '+' 在日语模式下也不翻页，但它们没有假名写法，按标点上屏处理，且只在已有编码时接管。
bool IsJapaneseMinusEqualPunctuationKey(UINT uCode, WCHAR wch, BOOL fComposing, CANDIDATE_MODE candidateMode,
                                        size_t keystrokeLength, const WCHAR *raw)
{
    return ClassifyJapaneseKey(uCode, wch, 0, Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed),
                               GetTemporaryJapanesePolicy(), raw, keystrokeLength,
                               fComposing || candidateMode != CANDIDATE_NONE)
               .Function == FUNCTION_PUNCTUATION;
}

bool IsCommitWithHighlightedCandidatePunctuationInCandidateMode(UINT uCode, WCHAR wch, CANDIDATE_MODE candidateMode,
                                                                const WCHAR *raw, size_t keystrokeLength)
{
    if (candidateMode == CANDIDATE_NONE)
    {
        return false;
    }

    // Candidate paging keys must keep their navigation semantics even if the
    // corresponding character is also listed in CommitWithHighlightedCandPunc.
    switch (uCode)
    {
    case VK_PRIOR:
    case VK_NEXT:
    case VK_HOME:
    case VK_END:
    case VK_TAB:
        return false;
    case VK_OEM_MINUS:
    case VK_OEM_PLUS:
        if (!IsJapaneseKeyMode(raw, keystrokeLength) || IsJapaneseLongVowelKey(uCode, wch, raw, keystrokeLength))
        {
            return false;
        }
        break;
    default:
        break;
    }

    return wch != 0 && Global::CommitWithHighlightedCandPunc.count(wch) > 0;
}

// 二三候选的 ; 与 '（engine/contracts/candidate_select_keys.h）：Server 发来的生效键里有它时，有候选（与数字选词同一个
// 条件）就按数字 2 / 3 选词。调用方先把编码用途（双拼 ing 韵母、辅助码引导键）判掉；日语模式下照旧，英文候选模式里
// 单引号仍是输入的一部分。生效时单引号不再是手动隔音符。
bool IsCandidateSlotCharacterKey(UINT uCode, WCHAR wch, const WCHAR *raw, size_t length)
{
    const unsigned flags = Global::CandidateSelectKeys.load(std::memory_order_relaxed);
    if (!FanyImeCandidateSelectKeys::IsEnabledCharacterKey(flags, uCode, wch) || IsJapaneseKeyMode(raw, length))
    {
        return false;
    }
    return uCode != VK_OEM_7 || (GetTemporaryJapanesePolicy() & FanyImeTemporaryJapanese::EnglishCandidates) == 0;
}

bool IsManualPinyinSeparatorInComposition(WCHAR wch, BOOL fComposing, CANDIDATE_MODE candidateMode,
                                          size_t keystrokeLength)
{
    if (wch != L'\'' || keystrokeLength == 0)
    {
        return false;
    }
    return fComposing || candidateMode != CANDIDATE_NONE;
}

// \ and / produce 、 as configured (engine/contracts/enumeration_comma.h).
bool ResolveEnumerationCommaKey(WCHAR wch, bool *isEnumerationComma)
{
    unsigned bit = 0;
    if (wch == L'\\')
        bit = FanyImeEnumerationComma::kBackslash;
    else if (wch == L'/')
        bit = FanyImeEnumerationComma::kSlash;
    else
    {
        *isEnumerationComma = false;
        return false;
    }
    *isEnumerationComma = (Global::EnumerationCommaKeys.load(std::memory_order_relaxed) & bit) != 0;
    return true;
}

struct SmartPunctuationMapping
{
    WCHAR chinese;
    WCHAR ascii;
};

constexpr SmartPunctuationMapping kSmartPunctuationMap[] = {
    {L'。', L'.'}, {L'，', L','}, {L'！', L'!'}, {L'？', L'?'}, {L'；', L';'}, {L'：', L':'},
    {L'、', L'/'}, {L'“', L'"'},  {L'”', L'"'},  {L'‘', L'\''}, {L'’', L'\''}, {L'【', L'['},
    {L'】', L']'}, {L'《', L'<'}, {L'》', L'>'}, {L'（', L'('}, {L'）', L')'},
};
} // namespace

bool UsesHorizontalArrowSelection()
{
    return Global::HorizontalArrowSelectionEnabled.load(std::memory_order_relaxed) && SupportsCompositionRestore();
}

FanyImeMultilingualInput::Target GetEffectiveLanguageSwitchTarget()
{
    return SupportsLanguageSwitchTarget() ? Global::LanguageSwitchTarget.load(std::memory_order_relaxed)
                                          : FanyImeMultilingualInput::Target::Follow;
}

bool UsesDirectHelpcodeEndTrigger()
{
    return Global::DirectHelpcodeEndTriggerKeys.load(std::memory_order_relaxed) != 0 && SupportsCompositionRestore();
}

namespace
{
const TipBoundState kUnboundState;
const TipBoundState *g_bound = &kUnboundState;
} // namespace

void TipBind(const TipBoundState *state)
{
    g_bound = state ? state : &kUnboundState;
}

const TipBoundState &TipBound()
{
    return *g_bound;
}

CompositionEngine::CompositionEngine(Host *host) : _host(host)
{
    // SetupPunctuationPair
    _punctuationPairs.push_back({L'"', L"“", L"”"});
    _punctuationPairs.push_back({L'\'', L"‘", L"’"});
    _punctuationNestPairs.push_back({L'<', L"《", L"〈", L'>', L"》", L"〉"});
}

//////////////////////////////////////////////////////////////////////
// Key classification
//////////////////////////////////////////////////////////////////////

BOOL CompositionEngine::IsVirtualKeyNeedForFreshComposition(UINT uCode, WCHAR *pwch, _KEYSTROKE_STATE *pKeyState)
{
    if (pKeyState)
    {
        pKeyState->Category = CATEGORY_NONE;
        pKeyState->Function = FUNCTION_NONE;
    }

    // Classify against an actually empty composition.
    if (IsManualPinyinSeparatorInComposition(pwch ? *pwch : 0, FALSE, CANDIDATE_NONE, 0))
    {
        if (pKeyState)
        {
            pKeyState->Category = CATEGORY_COMPOSING;
            pKeyState->Function = FUNCTION_INPUT;
        }
        return TRUE;
    }
    // 日语模式下 '-' 单独按也要起头组合，弹出候选框选长音符 ー 或普通 '-'。
    if (IsJapaneseLongVowelKey(uCode, pwch ? *pwch : 0, nullptr, 0))
    {
        if (pKeyState)
        {
            pKeyState->Category = CATEGORY_COMPOSING;
            pKeyState->Function = FUNCTION_INPUT;
        }
        return TRUE;
    }
    if (IsVirtualKeyKeystrokeComposition(uCode, pKeyState, FUNCTION_INPUT))
    {
        return TRUE;
    }
    if (pwch && IsWildcard() && IsWildcardChar(*pwch) && !IsDisableWildcardAtFirst())
    {
        if (pKeyState)
        {
            pKeyState->Category = CATEGORY_COMPOSING;
            pKeyState->Function = FUNCTION_INPUT;
        }
        return TRUE;
    }
    return FALSE;
}

BOOL CompositionEngine::IsVirtualKeyNeed(UINT uCode, WCHAR *pwch, BOOL fComposing, CANDIDATE_MODE candidateMode,
                                         BOOL hasCandidateWithWildcard, UINT modifiers, _KEYSTROKE_STATE *pKeyState)
{
    (void)hasCandidateWithWildcard;
    if (pKeyState)
    {
        pKeyState->Category = CATEGORY_NONE;
        pKeyState->Function = FUNCTION_NONE;
    }

    const WCHAR *buffer = _keystrokeBuffer.data();
    const size_t length = _keystrokeBuffer.size();

    if (candidateMode == CANDIDATE_ORIGINAL)
    {
        fComposing = FALSE;
    }

    const auto set = [pKeyState](KEYSTROKE_CATEGORY category, KEYSTROKE_FUNCTION function) {
        if (pKeyState)
        {
            pKeyState->Category = category;
            pKeyState->Function = function;
        }
        return TRUE;
    };

    if (IsManualPinyinSeparatorInComposition(pwch ? *pwch : 0, fComposing, candidateMode, length) &&
        !IsCandidateSlotCharacterKey(uCode, pwch ? *pwch : 0, buffer, length))
    {
        return set(CATEGORY_COMPOSING, FUNCTION_INPUT);
    }

    const bool japaneseMode = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    if (FanyImeTemporaryJapanese::RouteScriptKey(SupportsJapaneseScriptKeys(), japaneseMode,
                                                 GetTemporaryJapanesePolicy(), buffer, length, uCode, modifiers) ||
        FanyImeTemporaryJapanese::RouteCandidateKey(SupportsJapaneseCandidateKeys(), japaneseMode,
                                                    GetTemporaryJapanesePolicy(), buffer, length, uCode,
                                                    pwch ? *pwch : 0, modifiers))
    {
        return set(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
    }

    if (IsJapaneseLongVowelKey(uCode, pwch ? *pwch : 0, buffer, length))
    {
        return set(CATEGORY_COMPOSING, FUNCTION_INPUT);
    }

    // T-mode / V-mode input keys.
    if (IsDateTimeInputKey(uCode, pwch ? *pwch : 0, buffer, length, _caretPosition) ||
        IsVModeInputKey(pwch ? *pwch : 0, buffer, length, _caretPosition))
    {
        return set(CATEGORY_COMPOSING, FUNCTION_INPUT);
    }
    // V-mode: letters select, a is the first candidate. Without a page on screen there is nothing to select
    // and the letter keeps its usual meaning.
    if (candidateMode != CANDIDATE_NONE && IsVModeSelectionLetterKey(uCode, buffer, length))
    {
        return set(CATEGORY_CANDIDATE, FUNCTION_SELECT_BY_NUMBER);
    }
    // V-mode: a layout that produces ￥ / ¥ directly commits with punctuation, same as '$'.
    if (candidateMode != CANDIDATE_NONE && FanyImeVModeInput::IsCurrencySymbol(pwch ? *pwch : 0) &&
        FanyImeVModeInput::IsComposition(buffer, length, Global::VModeTrigger.load(std::memory_order_relaxed)))
    {
        return set(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
    }

    if (IsJapaneseMinusEqualPunctuationKey(uCode, pwch ? *pwch : 0, fComposing, candidateMode, length, buffer))
    {
        return set(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
    }

    // The Server owns the configurable comma/period behavior. Always route
    // these keys through it while candidates are active.
    const bool isCommaPeriodPagingKey = uCode == VK_OEM_COMMA || uCode == VK_OEM_PERIOD;
    const bool isBracketPagingKey = uCode == VK_OEM_4 || uCode == VK_OEM_6;
    const bool isMinusEqualPagingKey = (uCode == VK_OEM_MINUS || uCode == VK_OEM_PLUS) && !IsJapaneseKeyMode(buffer, length);
    if (candidateMode != CANDIDATE_NONE &&
        (isMinusEqualPagingKey || isCommaPeriodPagingKey || isBracketPagingKey || uCode == VK_TAB ||
         uCode == VK_PRIOR || uCode == VK_NEXT || uCode == VK_UP || uCode == VK_DOWN))
    {
        return set(CATEGORY_CANDIDATE, FUNCTION_SERVER_CANDIDATE_KEY);
    }

    if (candidateMode != CANDIDATE_NONE && (uCode == VK_LEFT || uCode == VK_RIGHT))
    {
        // 横排候选左右键选词开着时，移高亮还是移光标由 Server 定，TSF 只应用它的回复。
        if (UsesHorizontalArrowSelection())
        {
            return set(CATEGORY_COMPOSING,
                       uCode == VK_LEFT ? FUNCTION_MOVE_LEFT_CANDIDATE : FUNCTION_MOVE_RIGHT_CANDIDATE);
        }
        return set(CATEGORY_COMPOSING, uCode == VK_LEFT ? FUNCTION_MOVE_LEFT : FUNCTION_MOVE_RIGHT);
    }

    // Home / End jump the caret to the edges of the spelling, same as Left / Right in every candidate mode.
    if ((fComposing || candidateMode != CANDIDATE_NONE) && (uCode == VK_HOME || uCode == VK_END))
    {
        return set(CATEGORY_COMPOSING, uCode == VK_HOME ? FUNCTION_MOVE_HOME : FUNCTION_MOVE_END);
    }

    if (IsMicrosoftShuangpinIngKeyAt(uCode, pwch ? *pwch : 0, buffer, length, _caretPosition))
    {
        return set(CATEGORY_COMPOSING, FUNCTION_INPUT);
    }

    if (IsDirectHelpcodeEndTriggerRewriteKeyAt(uCode, pwch ? *pwch : 0, buffer, length, _caretPosition))
    {
        return set(CATEGORY_COMPOSING, FUNCTION_SERVER_COMPOSITION_REWRITE);
    }

    if (IsMidSentenceHelpcodeMarkerKey(uCode, pwch ? *pwch : 0, buffer, length, _caretPosition) ||
        IsEndHelpcodeMarkerKey(uCode, pwch ? *pwch : 0, buffer, length, _caretPosition) ||
        IsDirectHelpcodeSlashKey(uCode, pwch ? *pwch : 0, buffer, length, _caretPosition))
    {
        return set(CATEGORY_COMPOSING, FUNCTION_INPUT);
    }

    // 二三候选的 ; '：编码用途（上面的 ing 韵母、辅助码引导键）之后、标点顶高亮候选之前。派发时打上
    // FanyImePipeFlags::CandidateSlotSelect，Server 改写成数字 2 / 3 选词。
    if ((candidateMode != CANDIDATE_NONE || length > 0) &&
        IsCandidateSlotCharacterKey(uCode, pwch ? *pwch : 0, buffer, length))
    {
        return set(CATEGORY_CANDIDATE, FUNCTION_SELECT_BY_NUMBER);
    }

    if (IsCommitWithHighlightedCandidatePunctuationInCandidateMode(uCode, pwch ? *pwch : 0, candidateMode, buffer,
                                                                   length))
    {
        return set(CATEGORY_COMPOSING, FUNCTION_PUNCTUATION);
    }

    if (fComposing || candidateMode == CANDIDATE_INCREMENTAL || candidateMode == CANDIDATE_NONE)
    {
        if (IsVirtualKeyKeystrokeComposition(uCode, pKeyState, FUNCTION_NONE)) // 26 basic English chars
        {
            return TRUE;
        }
        else if ((IsWildcard() && pwch && IsWildcardChar(*pwch) && !IsDisableWildcardAtFirst()) ||
                 (IsWildcard() && pwch && IsWildcardChar(*pwch) && IsDisableWildcardAtFirst() && length))
        {
            return set(CATEGORY_COMPOSING, FUNCTION_INPUT);
        }
        else if (_hasWildcardIncludedInKeystrokeBuffer && uCode == VK_SPACE)
        {
            return set(CATEGORY_COMPOSING, FUNCTION_CONVERT_WILDCARD);
        }
        if (Global::PureShiftKeyUp)
        {
            return TRUE;
        }
    }

    if (candidateMode == CANDIDATE_ORIGINAL)
    {
        // 参考实现的 _KeystrokeCandidate / _KeystrokeCandidateWildcard 表从未填充，查表总是落空。
        // Candidate list could not handle key. We can try to restart the composition.
        if (IsVirtualKeyKeystrokeComposition(uCode, pKeyState, FUNCTION_INPUT))
        {
            return set(CATEGORY_CANDIDATE, FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT);
        }
    }

    if (!fComposing && candidateMode != CANDIDATE_ORIGINAL)
    {
        if (IsVirtualKeyKeystrokeComposition(uCode, pKeyState, FUNCTION_INPUT))
        {
            return TRUE;
        }
    }

    const bool shiftDown = (KeyboardState::Current().GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;

    // System pre-defined keystroke
    if (fComposing)
    {
        if (candidateMode != CANDIDATE_INCREMENTAL)
        {
            switch (uCode)
            {
            case VK_LEFT:
                return set(CATEGORY_COMPOSING, FUNCTION_MOVE_LEFT);
            case VK_RIGHT:
                return set(CATEGORY_COMPOSING, FUNCTION_MOVE_RIGHT);
            case VK_RETURN:
                return set(CATEGORY_COMPOSING, FUNCTION_FINALIZE_CANDIDATELIST);
            case VK_ESCAPE:
                return set(CATEGORY_COMPOSING, FUNCTION_CANCEL);
            case VK_BACK:
                return set(CATEGORY_COMPOSING, FUNCTION_BACKSPACE);
            case VK_DELETE:
                return set(CATEGORY_COMPOSING, FUNCTION_DELETE);
            case VK_UP:
                return set(CATEGORY_COMPOSING, FUNCTION_MOVE_UP);
            case VK_DOWN:
                return set(CATEGORY_COMPOSING, FUNCTION_MOVE_DOWN);
            case VK_PRIOR:
            case VK_OEM_MINUS:
                return set(CATEGORY_COMPOSING, FUNCTION_MOVE_PAGE_UP);
            case VK_NEXT:
            case VK_OEM_PLUS:
                return set(CATEGORY_COMPOSING, FUNCTION_MOVE_PAGE_DOWN);
            case VK_TAB:
                return set(CATEGORY_COMPOSING, shiftDown ? FUNCTION_MOVE_PAGE_UP : FUNCTION_MOVE_PAGE_DOWN);
            case VK_HOME:
                return set(CATEGORY_COMPOSING, FUNCTION_MOVE_PAGE_TOP);
            case VK_END:
                return set(CATEGORY_COMPOSING, FUNCTION_MOVE_PAGE_BOTTOM);
            case VK_SPACE:
                return set(CATEGORY_COMPOSING, FUNCTION_CONVERT);
            }
        }
        else
        {
            switch (uCode)
            {
            // VK_LEFT, VK_RIGHT - not eaten so the application could move the caret.
            case VK_LEFT:
            case VK_RIGHT:
                set(CATEGORY_INVOKE_COMPOSITION_EDIT_SESSION, FUNCTION_CANCEL);
                return FALSE;
            case VK_RETURN:
                // V 模式的回车上屏算式结果，结果只有服务端知道，要等它的回复。
                return set(CATEGORY_CANDIDATE, IsVModeComposition(buffer, length)
                                                   ? FUNCTION_FINALIZE_CANDIDATELIST
                                                   : FUNCTION_FINALIZE_CANDIDATELISTForVKReturn);
            case VK_ESCAPE:
                return set(CATEGORY_CANDIDATE, FUNCTION_CANCEL);
            case VK_BACK:
                return set(CATEGORY_COMPOSING, FUNCTION_BACKSPACE);
            case VK_DELETE:
                return set(CATEGORY_COMPOSING, FUNCTION_DELETE);
            case VK_UP:
                return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_UP);
            case VK_DOWN:
                return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_DOWN);
            case VK_PRIOR:
            case VK_OEM_MINUS:
                return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_PAGE_UP);
            case VK_NEXT:
            case VK_OEM_PLUS:
                return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_PAGE_DOWN);
            case VK_TAB:
                return set(CATEGORY_COMPOSING, shiftDown ? FUNCTION_MOVE_PAGE_UP : FUNCTION_MOVE_PAGE_DOWN);
            case VK_HOME:
                return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_PAGE_TOP);
            case VK_END:
                return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_PAGE_BOTTOM);
            case VK_SPACE:
                return set(CATEGORY_CANDIDATE, FUNCTION_CONVERT);
            }
        }
    }

    if (candidateMode == CANDIDATE_ORIGINAL)
    {
        switch (uCode)
        {
        case VK_UP:
            return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_UP);
        case VK_DOWN:
            return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_DOWN);
        case VK_PRIOR:
        case VK_OEM_MINUS:
            return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_PAGE_UP);
        case VK_NEXT:
        case VK_OEM_PLUS:
            return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_PAGE_DOWN);
        case VK_TAB:
            return set(CATEGORY_COMPOSING, shiftDown ? FUNCTION_MOVE_PAGE_UP : FUNCTION_MOVE_PAGE_DOWN);
        case VK_HOME:
            return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_PAGE_TOP);
        case VK_END:
            return set(CATEGORY_CANDIDATE, FUNCTION_MOVE_PAGE_BOTTOM);
        case VK_RETURN:
            return set(CATEGORY_CANDIDATE, FUNCTION_FINALIZE_CANDIDATELIST);
        case VK_SPACE:
            return set(CATEGORY_CANDIDATE, FUNCTION_CONVERT);
        case VK_BACK:
        case VK_DELETE:
        case VK_ESCAPE:
            return set(CATEGORY_CANDIDATE, FUNCTION_CANCEL);
        }
    }

    // Check whether the keystroke is number(for selecting candidate) and is in the range
    if (IsKeystrokeRange(uCode, pKeyState, candidateMode))
    {
        return TRUE;
    }
    else if (pKeyState && pKeyState->Category != CATEGORY_NONE)
    {
        return FALSE;
    }

    if (pwch && *pwch && !IsVirtualKeyKeystrokeComposition(uCode, pKeyState, FUNCTION_NONE))
    {
        set(CATEGORY_INVOKE_COMPOSITION_EDIT_SESSION, FUNCTION_FINALIZE_TEXTSTORE);
        return FALSE;
    }

    return FALSE;
}

bool CompositionEngine::IsMidSentenceHelpcodeTriggerKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length,
                                                        size_t caret)
{
    return IsMidSentenceHelpcodeMarkerKey(uCode, wch, buffer, length, caret) ||
           IsEndHelpcodeMarkerKey(uCode, wch, buffer, length, caret);
}

bool CompositionEngine::IsDirectHelpcodeInputKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length,
                                                 size_t caret)
{
    return IsDirectHelpcodeSlashKey(uCode, wch, buffer, length, caret) ||
           (Global::DirectHelpcodeEnabled.load(std::memory_order_relaxed) &&
            IsMicrosoftShuangpinIngKeyAt(uCode, wch, buffer, length, caret));
}

bool CompositionEngine::IsDateTimeInputKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length, size_t caret)
{
    const bool digit_key = (uCode >= L'0' && uCode <= L'9') || (uCode >= VK_NUMPAD0 && uCode <= VK_NUMPAD9);
    const bool digit = digit_key && wch >= L'0' && wch <= L'9';
    const bool slash = uCode == VK_OEM_2 && wch == L'/';
    const bool colon = uCode == VK_OEM_1 && wch == L':';
    return (digit || slash || colon) && buffer != nullptr &&
           FanyImeDateTimeInput::AcceptsAt(buffer, length, (std::min)(caret, length), wch, IsDateTimeModeActive());
}

bool CompositionEngine::IsVModeSelectionLetterKey(UINT uCode, const WCHAR *buffer, size_t length)
{
    // 字母是 V 模式的选词键（a 是第一个候选），不算编码键，所以这里不看光标位置：怎么按都是选词。
    return FanyImeVModeInput::IsSelectionLetter(uCode) && IsVModeComposition(buffer, length);
}

bool CompositionEngine::IsVModeComposition(const WCHAR *buffer, size_t length)
{
    return FanyImeVModeInput::IsComposition(buffer, length, Global::VModeTrigger.load(std::memory_order_relaxed));
}

bool CompositionEngine::IsVModeInputKey(WCHAR wch, const WCHAR *buffer, size_t length, size_t caret)
{
    return buffer != nullptr && FanyImeVModeInput::AcceptsAt(buffer, length, (std::min)(caret, length), wch,
                                                             Global::VModeTrigger.load(std::memory_order_relaxed));
}

bool CompositionEngine::IsDirectHelpcodeEndTriggerRewriteKey(UINT uCode, WCHAR wch, const WCHAR *buffer, size_t length,
                                                             size_t caret)
{
    return IsDirectHelpcodeEndTriggerRewriteKeyAt(uCode, wch, buffer, length, caret);
}

WCHAR CompositionEngine::NormalizeMidSentenceHelpcodeTrigger(WCHAR wch, const WCHAR *buffer, size_t length,
                                                             size_t caret)
{
    const UINT uCode = wch == L'`' ? VK_OEM_3 : wch == L';' ? VK_OEM_1 : 0;
    if (uCode == 0)
    {
        return wch;
    }
    if (IsMidSentenceHelpcodeMarkerKey(uCode, wch, buffer, length, caret))
    {
        return static_cast<WCHAR>(FanyImeMidSentenceHelpcode::kMarker);
    }
    if (IsEndHelpcodeMarkerKey(uCode, wch, buffer, length, caret))
    {
        return static_cast<WCHAR>(FanyImeMidSentenceHelpcode::kEndMarker);
    }
    return wch;
}

BOOL CompositionEngine::IsVirtualKeyKeystrokeComposition(UINT uCode, _KEYSTROKE_STATE *pKeyState,
                                                         KEYSTROKE_FUNCTION function)
{
    if (pKeyState == nullptr)
    {
        return FALSE;
    }

    pKeyState->Category = CATEGORY_NONE;
    pKeyState->Function = FUNCTION_NONE;

    // 26 basic English characters (SetKeystrokeTable: 'A'..'Z', no modifiers, FUNCTION_INPUT)
    if (uCode >= 'A' && uCode <= 'Z' &&
        (Global::ModifiersValue == 36 || Global::ModifiersValue == 260 || Global::ModifiersValue == 292 ||
         Global::CheckModifiers(Global::ModifiersValue, 0)))
    {
        if (function == FUNCTION_NONE || function == FUNCTION_INPUT)
        {
            pKeyState->Category = CATEGORY_COMPOSING;
            pKeyState->Function = FUNCTION_INPUT;
            return TRUE;
        }
    }

    return FALSE;
}

BOOL CompositionEngine::IsCandidateIndexKey(UINT vKey)
{
    return FanyImeCandidateDigitKey::IsCandidateDigitKey(vKey) ? TRUE : FALSE;
}

BOOL CompositionEngine::IsKeystrokeRange(UINT uCode, _KEYSTROKE_STATE *pKeyState, CANDIDATE_MODE candidateMode)
{
    if (pKeyState == nullptr)
    {
        return FALSE;
    }

    pKeyState->Category = CATEGORY_NONE;
    pKeyState->Function = FUNCTION_NONE;

    if (IsCandidateIndexKey(uCode))
    {
        if (candidateMode != CANDIDATE_NONE || GetVirtualKeyLength() > 0)
        {
            pKeyState->Category = CATEGORY_CANDIDATE;
            pKeyState->Function = FUNCTION_SELECT_BY_NUMBER;
            return TRUE;
        }
    }
    return FALSE;
}

//////////////////////////////////////////////////////////////////////
// Keystroke buffer
//////////////////////////////////////////////////////////////////////

BOOL CompositionEngine::AddVirtualKey(WCHAR wch)
{
    if (!wch)
    {
        return FALSE;
    }

    const size_t length = _keystrokeBuffer.size();
    _caretPosition = FanyImeTemporaryJapanese::ClampCaret(Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed),
                                                          GetTemporaryJapanesePolicy(), _keystrokeBuffer.data(),
                                                          length, _caretPosition);
    if (wch == L'\'' && ((_caretPosition > 0 && _keystrokeBuffer[_caretPosition - 1] == L'\'') ||
                         (_caretPosition < length && _keystrokeBuffer[_caretPosition] == L'\'')))
    {
        return TRUE;
    }

    // Check if the keystroke buffer has reached the maximum length
    if (length >= MAX_PINYIN_LENGTH)
    {
        return FALSE;
    }

    // Insert at the logical composition caret.
    _keystrokeBuffer.insert(_caretPosition, 1, wch);
    ++_caretPosition;
    return TRUE;
}

void CompositionEngine::RemoveVirtualKey(size_t dwIndex)
{
    if (dwIndex >= _keystrokeBuffer.size())
    {
        return;
    }
    _keystrokeBuffer.erase(dwIndex, 1);
    if (_caretPosition > dwIndex)
    {
        --_caretPosition;
    }
    _caretPosition = (std::min)(_caretPosition, _keystrokeBuffer.size());
}

BOOL CompositionEngine::RemoveVirtualKeyBeforeCaret()
{
    if (_caretPosition == 0 || _keystrokeBuffer.empty())
    {
        return FALSE;
    }
    if (!FanyImeTemporaryJapanese::CanBackspace(Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed),
                                                GetTemporaryJapanesePolicy(), _keystrokeBuffer.data(),
                                                _keystrokeBuffer.size(), _caretPosition))
        return FALSE;
    RemoveVirtualKey(_caretPosition - 1);
    return TRUE;
}

BOOL CompositionEngine::RemoveVirtualKeyAtCaret()
{
    if (_caretPosition >= _keystrokeBuffer.size())
    {
        return FALSE;
    }
    RemoveVirtualKey(_caretPosition);
    return TRUE;
}

BOOL CompositionEngine::MoveCaret(int offset)
{
    const long long next = static_cast<long long>(_caretPosition) + offset;
    if (!FanyImeTemporaryJapanese::CanMoveCaret(Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed),
                                                GetTemporaryJapanesePolicy(), _keystrokeBuffer.data(),
                                                _keystrokeBuffer.size(), next))
    {
        return FALSE;
    }
    _caretPosition = static_cast<size_t>(next);
    return TRUE;
}

void CompositionEngine::MoveCaretToEdge(bool toEnd)
{
    _caretPosition = toEnd ? _keystrokeBuffer.size()
                           : FanyImeTemporaryJapanese::MinimumCaret(
                                 Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed),
                                 GetTemporaryJapanesePolicy(), _keystrokeBuffer.data(), _keystrokeBuffer.size());
}

void CompositionEngine::SetRenderedPreedit(std::wstring preedit, size_t prefixLength, std::vector<size_t> caretMap)
{
    _renderedPreedit = std::move(preedit);
    _renderedPreeditPrefixLength = (std::min)(prefixLength, _renderedPreedit.size());
    _renderedPreeditCaretMap = std::move(caretMap);
}

size_t CompositionEngine::GetRenderedCaretPosition() const
{
    if (!_renderedPreeditCaretMap.empty() && _renderedPreeditCaretMap.size() == _keystrokeBuffer.size() + 1)
    {
        return (std::min)(_renderedPreeditCaretMap[(std::min)(_caretPosition, _keystrokeBuffer.size())],
                          _renderedPreedit.size());
    }
    size_t lettersBeforeCaret = 0;
    for (size_t i = 0; i < (std::min)(_caretPosition, _keystrokeBuffer.size()); ++i)
    {
        if (_keystrokeBuffer[i] != L'\'')
        {
            ++lettersBeforeCaret;
        }
    }
    size_t displayPosition = _renderedPreeditPrefixLength;
    size_t seenLetters = 0;
    while (displayPosition < _renderedPreedit.size() && seenLetters < lettersBeforeCaret)
    {
        if (_renderedPreedit[displayPosition] != L'\'')
        {
            ++seenLetters;
        }
        ++displayPosition;
    }
    if (_caretPosition > 0 && _caretPosition <= _keystrokeBuffer.size() &&
        _keystrokeBuffer[_caretPosition - 1] == L'\'')
    {
        while (displayPosition < _renderedPreedit.size() && _renderedPreedit[displayPosition] == L'\'')
        {
            ++displayPosition;
        }
    }
    return displayPosition;
}

void CompositionEngine::PurgeVirtualKey()
{
    _keystrokeBuffer.clear();
    _caretPosition = 0;
    _renderedPreedit.clear();
    _renderedPreeditPrefixLength = 0;
    _renderedPreeditCaretMap.clear();
}

bool CompositionEngine::GetReadingString(std::wstring &reading, BOOL *pIsWildcardIncluded)
{
    _hasWildcardIncludedInKeystrokeBuffer = FALSE;
    reading.clear();
    if (!_keystrokeBuffer.empty())
    {
        reading = _keystrokeBuffer;
        // V 模式的 * 是乘号不是通配符。
        const bool v_mode = FanyImeVModeInput::IsComposition(_keystrokeBuffer.data(), _keystrokeBuffer.size(),
                                                             Global::VModeTrigger.load(std::memory_order_relaxed));
        for (size_t index = 0; index < _keystrokeBuffer.size() && !v_mode; index++)
        {
            if (IsWildcard() && IsWildcardChar(_keystrokeBuffer[index]))
            {
                _hasWildcardIncludedInKeystrokeBuffer = TRUE;
            }
        }
    }
    if (pIsWildcardIncluded)
    {
        *pIsWildcardIncluded = _hasWildcardIncludedInKeystrokeBuffer;
    }
    return !reading.empty();
}

//////////////////////////////////////////////////////////////////////
// Preserved keys
//////////////////////////////////////////////////////////////////////

BOOL CompositionEngine::CheckShiftKeyOnly(PreservedKey key) const
{
    // 参考实现 CheckShiftKeyOnly：只有 Shift / Ctrl 单按的两个表项带「松开时只按了它」的条件。
    if (key == PreservedKey::ImeMode && !Global::IsShiftKeyDownOnly)
        return FALSE;
    if (key == PreservedKey::ImeMode03 && !Global::IsControlKeyDownOnly)
        return FALSE;
    return TRUE;
}

BOOL CompositionEngine::IsPreservedKeyEligible(PreservedKey key)
{
    const FanyUtils::SwitchLanguageHotkeys hotkeys = FanyUtils::ReadConfiguredSwitchLanguageHotkeys();
    switch (key)
    {
    case PreservedKey::ImeMode:
        return hotkeys.shift && CheckShiftKeyOnly(key);
    case PreservedKey::ImeMode02:
        return hotkeys.ctrl_alt_space && CheckShiftKeyOnly(key);
    case PreservedKey::ImeMode03:
        return hotkeys.ctrl && CheckShiftKeyOnly(key);
    case PreservedKey::EnglishInputMode:
    case PreservedKey::DoubleSingleByte:
    case PreservedKey::Punctuation:
        return CheckShiftKeyOnly(key);
    default:
        return FALSE;
    }
}

CompositionEngine::PreservedKeyAction CompositionEngine::GetPreservedKeyAction(PreservedKey key) const
{
    switch (key)
    {
    case PreservedKey::ImeMode:
    case PreservedKey::ImeMode02:
    case PreservedKey::ImeMode03:
        return PreservedKeyAction::ToggleImeMode;
    case PreservedKey::DoubleSingleByte:
        return PreservedKeyAction::ToggleDoubleSingleByteMode;
    case PreservedKey::Punctuation:
        return PreservedKeyAction::TogglePunctuationMode;
    default:
        return PreservedKeyAction::None;
    }
}

void CompositionEngine::OnPreservedKey(PreservedKey key, BOOL *pIsEaten, BOOL *pNeedToggleIMEMode,
                                       BOOL isPrevalidated, BOOL notifyServer)
{
    const PreservedKeyAction action = GetPreservedKeyAction(key);
    if (action == PreservedKeyAction::ToggleImeMode)
    {
        if (!isPrevalidated && (!CheckShiftKeyOnly(key) || !IsPreservedKeyEligible(key)))
        {
            *pIsEaten = FALSE;
            return;
        }
        BOOL isOpen = _keyboardOpen ? FALSE : TRUE;
        ReleaseConfiguredImeModeDefense();
        FanyUtils::RefreshPunctuationLockFromConfig();

        // Closing CN→EN while composing: keep KEYBOARD_OPENCLOSE open until
        // after EndComposition (CUAS/Win32 EDIT double-commits otherwise).
        const BOOL deferCloseUntilCompositionCommit = !isOpen && _host && _host->HostIsComposing();
        if (deferCloseUntilCompositionCommit)
        {
            _pendingImeModeAfterCompositionCommit = isOpen;
            _hasPendingImeModeAfterCompositionCommit = TRUE;
        }
        else
        {
            _hasPendingImeModeAfterCompositionCommit = FALSE;
            SetKeyboardOpenCompartment(isOpen);
            SyncPunctuationWithImeMode(isOpen);
        }
        // Announce the mode the user chose, even while a deferred close is
        // still waiting for the composition to commit.
        SendCaretStateSwitchEvent(FanyImePipeEventType::IMESwitch, isOpen != FALSE);

        *pIsEaten = TRUE;
        *pNeedToggleIMEMode = TRUE;

        if (notifyServer && _host)
        {
            _host->NotifyServerImeToggleKey();
        }
    }
    else if (action == PreservedKeyAction::ToggleDoubleSingleByteMode)
    {
        if (!isPrevalidated && !CheckShiftKeyOnly(key))
        {
            *pIsEaten = FALSE;
            return;
        }
        const BOOL isDouble = _doubleSingleByteOpen;
        SetDoubleSingleByteMode(isDouble ? FALSE : TRUE);
        SendCaretStateSwitchEvent(FanyImePipeEventType::DoubleSingleByteSwitch, isDouble == FALSE);
        *pIsEaten = TRUE;
    }
    else if (action == PreservedKeyAction::TogglePunctuationMode)
    {
        if (!isPrevalidated && !CheckShiftKeyOnly(key))
        {
            *pIsEaten = FALSE;
            return;
        }
        // Ctrl + .: toggle Chinese/English punctuation
        const BOOL isPunctuation = _punctuationOpen;
        SetPunctuationMode(isPunctuation ? FALSE : TRUE);
        // A configured punctuation lock can reject the toggle; stay silent then.
        if (_punctuationOpen != isPunctuation)
        {
            SendCaretStateSwitchEvent(FanyImePipeEventType::PuncSwitch, _punctuationOpen != FALSE);
        }
        *pIsEaten = TRUE;
    }
    else
    {
        *pIsEaten = FALSE;
    }
    *pIsEaten = TRUE;
}

//////////////////////////////////////////////////////////////////////
// Input modes (compartments)
//////////////////////////////////////////////////////////////////////

HRESULT CompositionEngine::SetKeyboardOpenCompartment(BOOL isOpen)
{
    const BOOL previous = _keyboardOpen;
    _keyboardOpen = isOpen ? TRUE : FALSE;
    if (previous != _keyboardOpen)
    {
        // CompartmentCallback(OPENCLOSE)：标点跟随 IME 状态（锁定的除外），然后发状态快照。
        FanyUtils::RefreshPunctuationLockFromConfig();
        const BOOL desiredPunctuation = Global::ResolveFollowedPunctuationOpen(_keyboardOpen);
        if (desiredPunctuation != _punctuationOpen)
        {
            _punctuationOpen = desiredPunctuation;
            if (_host)
                _host->OnCompartmentChanged(Compartment::Punctuation, false);
        }
        SyncCharacterWidthWithImeMode(_keyboardOpen);
        if (_host)
            _host->OnCompartmentChanged(Compartment::KeyboardOpen, false);
    }
    return S_OK;
}

void CompositionEngine::ToggleIMEMode()
{
    ReleaseConfiguredImeModeDefense();
    const BOOL isOpen = _keyboardOpen;
    SetKeyboardOpenCompartment(isOpen ? FALSE : TRUE);
    SyncPunctuationWithImeMode(isOpen ? FALSE : TRUE);
}

void CompositionEngine::SetIMEMode(BOOL bOpen)
{
    if (_keyboardOpen != (bOpen ? TRUE : FALSE))
    {
        ReleaseConfiguredImeModeDefense();
        SetKeyboardOpenCompartment(bOpen);
        if (_host != nullptr)
        {
            _host->HostClearPairedPunctuationStack();
        }
    }
}

HRESULT CompositionEngine::SetIMEModeForLanguageSwitch(BOOL bOpen)
{
    if (_keyboardOpen == (bOpen ? TRUE : FALSE))
    {
        return S_OK;
    }
    ReleaseConfiguredImeModeDefense();
    SetKeyboardOpenCompartment(bOpen);
    // Same punctuation follow-up as the binary toggle (OnPreservedKey).
    SyncPunctuationWithImeMode(bOpen);
    return S_OK;
}

void CompositionEngine::SyncPunctuationWithImeMode(BOOL isOpen)
{
    SetPunctuationMode(
        FollowedPunctuationOpen(isOpen != FALSE, Global::CapsLockEnabled.load(std::memory_order_relaxed)) ? TRUE
                                                                                                           : FALSE);
}

void CompositionEngine::SyncPunctuationWithCapsLock(bool capsLockEnabled)
{
    if (!ShouldResyncPunctuationForCapsLock(_capsLockPunctuationKnown, _capsLockPunctuationApplied, capsLockEnabled))
    {
        return;
    }
    _capsLockPunctuationKnown = true;
    _capsLockPunctuationApplied = capsLockEnabled;
    SetPunctuationMode(FollowedPunctuationOpen(_keyboardOpen != FALSE, capsLockEnabled) ? TRUE : FALSE);
}

void CompositionEngine::ApplyPendingImeModeAfterCompositionCommit()
{
    if (!_hasPendingImeModeAfterCompositionCommit)
    {
        return;
    }
    _hasPendingImeModeAfterCompositionCommit = FALSE;
    const BOOL isOpen = _pendingImeModeAfterCompositionCommit;
    SetKeyboardOpenCompartment(isOpen);
    SyncPunctuationWithImeMode(isOpen);
}

void CompositionEngine::ApplyPunctuationLock(int lock)
{
    const bool resync = lock != Global::PunctuationLock::Follow || _appliedPunctuationLock != lock;
    _appliedPunctuationLock = lock;
    // 解除锁定时回到跟随中英文的标点；一直没锁时不动，用户可能用快捷键单独切过。
    if (resync)
        SetPunctuationMode(FollowedPunctuationOpen(_keyboardOpen != FALSE, _capsLockPunctuationApplied) ? TRUE : FALSE);
}

void CompositionEngine::SetPunctuationMode(BOOL bOpen)
{
    FanyUtils::RefreshPunctuationLockFromConfig();
    bOpen = Global::ResolvePunctuationOpen(bOpen);
    if (_punctuationOpen != (bOpen ? TRUE : FALSE))
    {
        _punctuationOpen = bOpen ? TRUE : FALSE;
        if (_host != nullptr)
        {
            // The closing halves already on screen can no longer be stepped
            // over once the mode decides a different character for the key.
            _host->HostClearPairedPunctuationStack();
            _host->OnCompartmentChanged(Compartment::Punctuation, false);
        }
    }
}

void CompositionEngine::SetDoubleSingleByteMode(BOOL bOpen)
{
    if (_doubleSingleByteOpen != (bOpen ? TRUE : FALSE))
    {
        _doubleSingleByteOpen = bOpen ? TRUE : FALSE;
        if (FanyCharacterWidthFollowsLanguage::ShouldLearnWidthPreference(
                _suppressWidthPreferenceLearning,
                Global::FullwidthFollowsLanguageEnabled.load(std::memory_order_relaxed), _keyboardOpen != FALSE))
        {
            const bool fullwidth = _doubleSingleByteOpen != FALSE;
            const bool japanese = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
            std::atomic_bool &remembered =
                japanese ? Global::JapaneseFullwidthEnabled : Global::ChineseFullwidthEnabled;
            if (remembered.exchange(fullwidth, std::memory_order_relaxed) != fullwidth && _host)
                _host->NotifyFullwidthPreference(fullwidth, japanese);
        }
        if (_host)
            _host->OnCompartmentChanged(Compartment::DoubleSingleByte, false);
    }
}

void CompositionEngine::SyncCharacterWidthWithImeMode(BOOL isOpen)
{
    const int width = FanyCharacterWidthFollowsLanguage::WidthModeForLanguage(
        Global::FullwidthFollowsLanguageEnabled.load(std::memory_order_relaxed), isOpen != FALSE,
        Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed),
        Global::ChineseFullwidthEnabled.load(std::memory_order_relaxed),
        Global::JapaneseFullwidthEnabled.load(std::memory_order_relaxed));
    if (width < 0)
    {
        return;
    }
    const bool previousSuppression = _suppressWidthPreferenceLearning;
    _suppressWidthPreferenceLearning = true;
    SetDoubleSingleByteMode(width != 0 ? TRUE : FALSE);
    _suppressWidthPreferenceLearning = previousSuppression;
}

void CompositionEngine::InitializeCompartments()
{
    // Default CN/EN on IME activate / switch-in (input.default_ime_mode).
    const BOOL openChinese = FanyUtils::ReadConfiguredDefaultImeModeChinese();
    Global::JapaneseInputModeEnabled.store(FanyUtils::ReadConfiguredJapaneseInputMode() != FALSE,
                                           std::memory_order_relaxed);
    _keyboardOpen = openChinese;
    _defendConfiguredImeMode = TRUE;
    _doubleSingleByteOpen = FALSE;
    _capsLockPunctuationKnown = true;
    _capsLockPunctuationApplied = Global::CapsLockEnabled.load(std::memory_order_relaxed);
    FanyUtils::RefreshPunctuationLockFromConfig();
    _punctuationOpen = Global::ResolvePunctuationOpen(
        FollowedPunctuationOpen(openChinese != FALSE, _capsLockPunctuationApplied) ? TRUE : FALSE);
    SyncCharacterWidthWithImeMode(openChinese);
    if (_host)
        _host->OnCompartmentChanged(Compartment::KeyboardOpen, false);
}

void CompositionEngine::SetKeyboardOpenFromExternal(BOOL isOpen)
{
    // 参考实现：语言栏点击直接写 OPENCLOSE，CompartmentCallback 把非抑制的边沿当作用户选择，从中文
    // 切到英文时先提交正在进行的组合（CommitCompositionOnExternalKeyboardClose）。
    const BOOL wasOpen = _keyboardOpen;
    if (wasOpen == (isOpen ? TRUE : FALSE))
        return;
    ReleaseConfiguredImeModeDefense();
    _keyboardOpen = isOpen ? TRUE : FALSE;
    FanyUtils::RefreshPunctuationLockFromConfig();
    const BOOL desiredPunctuation = Global::ResolveFollowedPunctuationOpen(_keyboardOpen);
    if (desiredPunctuation != _punctuationOpen)
    {
        _punctuationOpen = desiredPunctuation;
        if (_host)
            _host->OnCompartmentChanged(Compartment::Punctuation, true);
    }
    SyncCharacterWidthWithImeMode(_keyboardOpen);
    if (_host)
        _host->OnCompartmentChanged(Compartment::KeyboardOpen, wasOpen && !isOpen);
}

void CompositionEngine::SendCaretStateSwitchEvent(UINT eventType, bool enabled, UINT trigger, bool capsLockEnabled)
{
    if (_host)
    {
        if (trigger == FanyImeCaretStateTrigger::UserToggle)
            capsLockEnabled = Global::CapsLockEnabled.load(std::memory_order_relaxed);
        _host->SendCaretStateSwitchEvent(eventType, enabled, trigger, capsLockEnabled);
    }
}

//////////////////////////////////////////////////////////////////////
// Punctuation
//////////////////////////////////////////////////////////////////////

BOOL CompositionEngine::IsPunctuation(WCHAR wch)
{
    bool isEnumerationComma = false;
    if (ResolveEnumerationCommaKey(wch, &isEnumerationComma))
    {
        return isEnumerationComma ? TRUE : FALSE;
    }

    for (const _PUNCTUATION &entry : Global::PunctuationTable)
    {
        if (entry._Code == wch)
            return TRUE;
    }
    for (const PunctuationPair &pair : _punctuationPairs)
    {
        if (pair.code == wch)
            return TRUE;
    }
    for (const PunctuationNestPair &pair : _punctuationNestPairs)
    {
        if (pair.codeBegin == wch || pair.codeEnd == wch)
            return TRUE;
    }
    return FALSE;
}

const WCHAR *CompositionEngine::GetPunctuation(WCHAR wch)
{
    bool isEnumerationComma = false;
    if (ResolveEnumerationCommaKey(wch, &isEnumerationComma))
    {
        return isEnumerationComma ? L"、" : nullptr;
    }

    for (const _PUNCTUATION &entry : Global::PunctuationTable)
    {
        if (entry._Code == wch)
            return entry._Punctuation;
    }

    for (PunctuationPair &pair : _punctuationPairs)
    {
        if (pair.code == wch)
        {
            if (!pair.isPairToggle)
            {
                pair.isPairToggle = true;
                return pair.punctuation.c_str();
            }
            pair.isPairToggle = false;
            return pair.pair.c_str();
        }
    }

    for (PunctuationNestPair &pair : _punctuationNestPairs)
    {
        if (pair.codeBegin == wch)
        {
            if (pair.nestCount++ == 0)
                return pair.punctuationBegin.c_str();
            return pair.pairBegin.c_str();
        }
        if (pair.codeEnd == wch)
        {
            // An unmatched closing mark must leave the depth at zero.
            if (pair.nestCount == 0)
                return pair.punctuationEnd.c_str();
            if (--pair.nestCount == 0)
                return pair.punctuationEnd.c_str();
            return pair.pairEnd.c_str();
        }
    }
    return nullptr;
}

void CompositionEngine::BalanceNestPairAfterAutoClose(WCHAR openingCode)
{
    for (PunctuationNestPair &pair : _punctuationNestPairs)
    {
        if (pair.codeBegin == openingCode)
        {
            if (pair.nestCount > 0)
                --pair.nestCount;
            return;
        }
    }
}

BOOL CompositionEngine::IsSmartAsciiPunctuationKey(WCHAR wch)
{
    // Matches rime-ice punctuator/digit_separators: ",.:"
    return wch == L',' || wch == L'.' || wch == L':';
}

bool CompositionEngine::IsSmartPunctuationChinese(WCHAR ch)
{
    for (const SmartPunctuationMapping &mapping : kSmartPunctuationMap)
    {
        if (mapping.chinese == ch)
            return true;
    }
    return false;
}

WCHAR CompositionEngine::GetSmartPunctuationAscii(WCHAR chinese)
{
    // 顿号跟随中文标点下出顿号的键位设定（EnumerationCommaKeysChanged）。
    if (chinese == L'、')
    {
        const unsigned keys = Global::EnumerationCommaKeys.load(std::memory_order_relaxed);
        return (keys & FanyImeEnumerationComma::kSlash) != 0 ? L'/' : L'\\';
    }
    for (const SmartPunctuationMapping &mapping : kSmartPunctuationMap)
    {
        if (mapping.chinese == chinese)
            return mapping.ascii;
    }
    return 0;
}

std::wstring CompositionEngine::ResolvePunctuation(WCHAR wch, WCHAR precedingChar)
{
    if (Global::SmartPunctuationEnabled.load(std::memory_order_relaxed) && IsSmartAsciiPunctuationKey(wch))
    {
        const bool afterDigit = precedingChar >= L'0' && precedingChar <= L'9';
        const bool afterLetter =
            (precedingChar >= L'A' && precedingChar <= L'Z') || (precedingChar >= L'a' && precedingChar <= L'z');
        if ((afterDigit && Global::SmartPunctuationDirectDigitEnabled.load(std::memory_order_relaxed)) ||
            (afterLetter && Global::SmartPunctuationDirectLetterEnabled.load(std::memory_order_relaxed)))
        {
            return std::wstring(1, wch);
        }
    }

    const WCHAR *punctuation = GetPunctuation(wch);
    return punctuation ? std::wstring(punctuation) : std::wstring();
}

BOOL CompositionEngine::IsDoubleSingleByte(WCHAR wch)
{
    return (L' ' <= wch && wch <= L'~') ? TRUE : FALSE;
}
