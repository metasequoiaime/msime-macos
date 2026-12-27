// TextService：按键处理函数、组字与上屏、候选会话、智能标点与成对标点。
// 对应参考实现 Key/KeyStateCategory.cpp（分发）、Key/KeyHandler.cpp（组字处理）、
// UI/CandidateListUIPresenter.cpp（候选键处理与候选会话）、Composition/Composition.cpp、
// Composition/EndComposition.cpp、Composition/StartComposition.cpp。
//
// TSF 的组合（ITfComposition 的范围）在这里是 _compositionText，显示成宿主的 marked text：
//   _AddComposingAndChar / _SetCompositionTextAndSelection / _InsertTextToComposition  改组合文本
//   _TerminateComposition   结束组合：组合文本上屏（InsertText），空组合只清 marked text
//   _RemoveDummyCompositionForComposing  清空组合文本（随后的结束就成了取消）
//   _AddCharAndFinalize     没有组合时直接写进文档（第三个上屏出口，统计在这里计数）
// 组合文本的改动在一次处理结束时才推给宿主（_FlushMarkedText），中间态不闪烁。

#include "text_service.h"
#include "engine/contracts/character_width.h"

#include <algorithm>
#include <cwctype>

#include "stats_collector.h"
#include "tip_config.h"
#include "tip_globals.h"
#include "tip_log.h"
#include "engine/contracts/preedit_caret_map.h"
#include "engine/contracts/romaji_preedit.h"
#include "engine/contracts/japanese_bracket_candidates.h"
#include "engine/contracts/multilingual_input.h"
#include "engine/contracts/romaji_preedit.h"
#include "japanese_pair_punctuation.h"
#include "config/ime_config.h"

namespace
{
constexpr HRESULT kHrProjectionInvalidated = static_cast<HRESULT>(0x0004A002);
constexpr HRESULT kHrCommitReplyAmbiguous = static_cast<HRESULT>(0x8004A001u);
constexpr size_t PAIRED_PUNCTUATION_MAX_DEPTH = 16;
constexpr auto SMART_PUNCTUATION_REPEAT_INTERVAL = std::chrono::milliseconds(2000);

WCHAR GetPairedPunctuationStepOverCandidate(WCHAR wch, const std::wstring &resolved)
{
    if (resolved.size() != 1)
    {
        return 0;
    }
    if (wch == L'"')
    {
        return L'”';
    }
    if (wch == L'\'')
    {
        return L'’';
    }
    return FanyPairedPunctuation::IsClosing(resolved[0]) ? resolved[0] : 0;
}

// Key/PunctuationCommitText.h
std::wstring BuildPunctuationCommitText(const std::wstring &creatingWordPrefix, const std::wstring &punctuationText)
{
    if (creatingWordPrefix.empty())
    {
        return punctuationText;
    }
    return creatingWordPrefix + punctuationText;
}

// IPC/CommitCandidateAndContinuePayload.h
bool ParseCommitCandidateAndContinuePayload(const std::wstring &payload, std::size_t &out_consumed,
                                            std::wstring &out_text)
{
    const std::size_t tab = payload.find(L'\t');
    if (tab == std::wstring::npos || tab == 0)
    {
        return false;
    }
    constexpr std::size_t kMaxConsumed = 1u << 20;
    std::size_t consumed = 0;
    for (std::size_t i = 0; i < tab; ++i)
    {
        const wchar_t ch = payload[i];
        if (ch < L'0' || ch > L'9')
        {
            return false;
        }
        consumed = consumed * 10 + static_cast<std::size_t>(ch - L'0');
        if (consumed > kMaxConsumed)
        {
            return false;
        }
    }
    out_consumed = consumed;
    out_text = payload.substr(tab + 1);
    return true;
}
} // namespace

// ---------------------------------------------------------------------------------------------------
// KeyStateCategory：按类别分发（CKeyStateComposing / CKeyStateCandidate / 基类）
// ---------------------------------------------------------------------------------------------------

HRESULT TextService::_KeyStateHandler(KEYSTROKE_CATEGORY category, KEYSTROKE_FUNCTION function, UINT code, WCHAR wch,
                                      std::uint64_t requestId, const std::wstring &prefetchedText)
{
    const bool composing = category == CATEGORY_COMPOSING;
    const bool candidate = category == CATEGORY_CANDIDATE;
    switch (function)
    {
    case FUNCTION_INPUT:
        return composing ? _HandleCompositionInput(wch, requestId) : E_NOTIMPL;
    case FUNCTION_FINALIZE_TEXTSTORE_AND_INPUT:
        if (!composing)
            return E_NOTIMPL;
        _HandleCompositionFinalize(FALSE);
        return _HandleCompositionInput(wch, requestId);
    case FUNCTION_FINALIZE_TEXTSTORE:
        return composing ? _HandleCompositionFinalize(FALSE) : E_NOTIMPL;
    case FUNCTION_FINALIZE_CANDIDATELIST_AND_INPUT:
        if (composing)
        {
            _HandleCompositionFinalize(TRUE);
            return _HandleCompositionInput(wch, requestId);
        }
        if (candidate)
        {
            const HRESULT finalizeHr = _HandleCandidateFinalize(requestId, prefetchedText);
            if (finalizeHr == kHrCommitReplyAmbiguous || FAILED(finalizeHr))
            {
                return finalizeHr;
            }
            return _HandleCompositionInput(wch, requestId);
        }
        return E_NOTIMPL;
    case FUNCTION_FINALIZE_CANDIDATELIST:
        if (composing)
            return _HandleCompositionFinalize(TRUE);
        if (candidate)
            return _HandleCandidateFinalize(requestId, prefetchedText);
        return E_NOTIMPL;
    case FUNCTION_FINALIZE_CANDIDATELISTForVKReturn:
        return candidate ? _HandleCandidateFinalizeForVKReturn() : E_NOTIMPL;
    case FUNCTION_INSERT_TEXT:
        return _HandleInsertText(prefetchedText);
    case FUNCTION_LANGUAGE_SWITCH_MODE:
        return _HandleLanguageSwitchMode(code, prefetchedText);
    case FUNCTION_UPDATE_VOICE_COMPOSITION:
        return _HandleUpdateVoiceComposition(prefetchedText);
    case FUNCTION_COMMIT_VOICE_COMPOSITION:
        return _HandleCommitVoiceComposition(prefetchedText);
    case FUNCTION_CANCEL_VOICE_COMPOSITION:
        return _HandleCancelVoiceComposition();
    case FUNCTION_CONVERT:
        if (composing)
            return code == VK_SPACE ? _HandleCandidateFinalize(requestId, prefetchedText)
                                    : _HandleCompositionConvert(FALSE);
        if (candidate)
        {
            if (code == VK_SPACE)
                return _HandleCandidateFinalize(requestId, prefetchedText);
            // _HandleCandidateConvert → _HandleCandidateWorker
            return _candidatePresenter ? _HandleCandidateFinalize(requestId, prefetchedText) : S_OK;
        }
        return E_NOTIMPL;
    case FUNCTION_CONVERT_WILDCARD:
        return composing ? _HandleCompositionConvert(TRUE) : E_NOTIMPL;
    case FUNCTION_CANCEL:
        if (composing || candidate)
            return code == VK_ESCAPE ? _HandleEscapeCancel(requestId) : _HandleCancel();
        return E_NOTIMPL;
    case FUNCTION_TOGGLE_IME_MODE:
        return composing ? _HandleToogleIMEMode() : E_NOTIMPL;
    case FUNCTION_BACKSPACE:
        return composing ? _HandleCompositionBackspace(requestId) : E_NOTIMPL;
    case FUNCTION_BACKSPACE_SEGMENT:
        return composing ? _HandleCompositionBackspaceSegment(requestId) : E_NOTIMPL;
    case FUNCTION_DELETE:
        return composing ? _HandleCompositionDelete(requestId) : E_NOTIMPL;
    case FUNCTION_MOVE_LEFT:
    case FUNCTION_MOVE_RIGHT:
    case FUNCTION_MOVE_UP:
    case FUNCTION_MOVE_DOWN:
    case FUNCTION_MOVE_PAGE_UP:
    case FUNCTION_MOVE_PAGE_DOWN:
    case FUNCTION_MOVE_PAGE_TOP:
    case FUNCTION_MOVE_PAGE_BOTTOM:
    case FUNCTION_MOVE_HOME:
    case FUNCTION_MOVE_END:
        if (composing)
            return _HandleCompositionArrowKey(function, requestId);
        if (candidate)
            return _HandleCandidateArrowKey(function, requestId);
        return E_NOTIMPL;
    case FUNCTION_MOVE_LEFT_SEGMENT:
    case FUNCTION_MOVE_RIGHT_SEGMENT:
    case FUNCTION_MOVE_LEFT_CANDIDATE:
    case FUNCTION_MOVE_RIGHT_CANDIDATE:
        return composing ? _HandleCompositionArrowKeySegment(function, requestId) : E_NOTIMPL;
    case FUNCTION_DOUBLE_SINGLE_BYTE:
        return composing ? _HandleCompositionDoubleSingleByte(wch) : E_NOTIMPL;
    case FUNCTION_PUNCTUATION:
        if (!composing)
            return E_NOTIMPL;
        if (_candidateMode == CANDIDATE_NONE && !_composing)
            return _HandleDirectPunctuation(code, wch, requestId, prefetchedText);
        return _HandleCompositionPunctuation(code, wch, requestId, prefetchedText);
    case FUNCTION_APPLY_COMPOSITION_RESTORE:
        return _HandleApplyCompositionRestore(prefetchedText);
    case FUNCTION_SERVER_COMPOSITION_REWRITE:
        return S_OK;
    case FUNCTION_SELECT_BY_NUMBER:
        return candidate ? _HandleCandidateFinalize(requestId, prefetchedText) : E_NOTIMPL;
    default:
        break;
    }
    return E_INVALIDARG;
}

// ---------------------------------------------------------------------------------------------------
// KeyHandler.cpp
// ---------------------------------------------------------------------------------------------------

void TextService::_DeleteCandidateList()
{
    _engine.PurgeVirtualKey();
    if (_candidatePresenter)
    {
        _candidatePresenter = false;
        // _ScheduleCandidatePresenterCleanup → _PrepareForAsyncCleanup → EndCandidateUiSession
        _EndCandidateUiSession();
        _candidateMode = CANDIDATE_NONE;
        _isCandidateWithWildcard = FALSE;
    }
}

HRESULT TextService::_HandleComplete()
{
    _toggleImeFallbackBuffer.clear();
    _wordForCreatingWord.clear();
    _pendingCreateWordPreedit.clear();
    _DeleteCandidateList();
    _TerminateComposition();
    return S_OK;
}

HRESULT TextService::_HandleCompleteCommitFirst()
{
    _toggleImeFallbackBuffer.clear();
    _wordForCreatingWord.clear();
    _pendingCreateWordPreedit.clear();
    _DeleteCandidateList();
    _TerminateComposition();
    return S_OK;
}

HRESULT TextService::_HandleCancel()
{
    _toggleImeFallbackBuffer.clear();
    _wordForCreatingWord.clear();
    _pendingCreateWordPreedit.clear();
    _RemoveDummyCompositionForComposing();
    _DeleteCandidateList();
    _TerminateComposition();
    return S_OK;
}

HRESULT TextService::_HandleEscapeCancel(std::uint64_t requestId)
{
    if (!_wordForCreatingWord.empty() && SupportsCompositionRestore() && requestId != FANY_IME_NO_REQUEST_ID)
    {
        const ServerReply reply = _TryReadReply(requestId);
        if (reply.msgType == FanyImeReplyType::CompositionRestored)
        {
            CreatingWordPayload payload;
            if (ParseCreatingWordPayload(reply.text, payload))
            {
                return _ApplyCreatingWordPayload(payload);
            }
        }
    }
    return _HandleCancel();
}

void TextService::_ClearCreatingWordState()
{
    _toggleImeFallbackBuffer.clear();
    _wordForCreatingWord.clear();
    _pendingCreateWordPreedit.clear();
}

std::wstring TextService::_ApplyCharacterWidthForCommit(const std::wstring &text) const
{
    if (!_engine.GetDoubleSingleByteMode())
        return text;
    return FanyImeCharacterWidth::ToFullWidth(text);
}

HRESULT TextService::_HandleToogleIMEMode()
{
    std::wstring commitString = _wordForCreatingWord;
    const std::wstring &keystrokeBuffer = _engine.GetKeystrokeBuffer();
    if (!keystrokeBuffer.empty())
    {
        commitString.append(keystrokeBuffer);
    }
    else if (!_toggleImeFallbackBuffer.empty())
    {
        commitString += _toggleImeFallbackBuffer;
    }

    _wordForCreatingWord.clear();
    _engine.PurgeVirtualKey();
    _toggleImeFallbackBuffer.clear();

    if (!commitString.empty())
    {
        commitString = _ApplyCharacterWidthForCommit(commitString);
        const HRESULT hr = _AddCharAndFinalize(commitString);
        if (SUCCEEDED(hr))
        {
            _HandleComplete();
        }
        else
        {
            _HandleCancel();
        }
    }
    else
    {
        _HandleComplete();
    }

    _engine.ApplyPendingImeModeAfterCompositionCommit();
    return S_OK;
}

HRESULT TextService::_HandleInsertText(const std::wstring &text)
{
    if (text.empty())
    {
        return S_OK;
    }
    const HRESULT hr = _AddCharAndFinalize(text);
    if (FAILED(hr))
    {
        return hr;
    }
    return _HandleCompleteCommitFirst();
}

HRESULT TextService::_HandleLanguageSwitchMode(UINT code, const std::wstring &payload)
{
    FanyImeMultilingualInput::Mode destination;
    std::wstring commitText;
    if (!FanyImeMultilingualInput::ParsePayload(payload, destination, commitText))
    {
        return E_INVALIDARG;
    }
    const bool japanese = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    const auto expectedDestination =
        code == 'R' ? (japanese ? FanyImeMultilingualInput::Mode::Chinese : FanyImeMultilingualInput::Mode::Japanese)
                    : FanyImeMultilingualInput::DestinationForTarget(_engine.GetIMEMode() != FALSE, japanese,
                                                                     GetEffectiveLanguageSwitchTarget(), false);
    if (!commitText.empty())
    {
        const HRESULT result = _composing ? _SetCompositionTextAndSelection(commitText) : _AddCharAndFinalize(commitText);
        if (result != S_OK)
        {
            return result;
        }
    }
    HRESULT result = _HandleCompleteCommitFirst();
    if (result != S_OK)
    {
        return result;
    }
    result = _engine.SetIMEModeForLanguageSwitch(destination != FanyImeMultilingualInput::Mode::English);
    if (result != S_OK)
    {
        return result;
    }
    if (destination != FanyImeMultilingualInput::Mode::English)
    {
        Global::JapaneseInputModeEnabled.store(destination == FanyImeMultilingualInput::Mode::Japanese,
                                               std::memory_order_relaxed);
    }
    // 中文 ↔ 日语不改变开关状态，宽度要在这里按新语言恢复。
    _engine.SyncCharacterWidthWithImeMode(destination != FanyImeMultilingualInput::Mode::English);
    _ClearPairedPunctuationStack();
    _engine.SendCaretStateSwitchEvent(FanyImePipeEventType::IMESwitch,
                                      destination != FanyImeMultilingualInput::Mode::English);
    _SendCurrentImeStatusSnapshot();
    _NotifyStatusObserver();
    return destination == expectedDestination ? S_OK : kHrProjectionInvalidated;
}

HRESULT TextService::_HandleCommitCandidateAndContinue(const std::wstring &payload)
{
    std::size_t consumed = 0;
    std::wstring commitText;
    if (!ParseCommitCandidateAndContinuePayload(payload, consumed, commitText))
    {
        return E_INVALIDARG;
    }
    const std::wstring buffer = _engine.GetKeystrokeBuffer();

    const std::wstring sourceText = commitText;
    commitText = _ApplyCharacterWidthForCommit(commitText);
    if (!_composing)
    {
        if (commitText.empty())
        {
            return S_OK;
        }
        const HRESULT hr = _AddCharAndFinalize(commitText);
        _FlushMarkedText();
        return hr;
    }

    const std::size_t consume = (std::min)(consumed, buffer.size());
    const std::wstring remainder = buffer.substr(consume);
    const std::wstring remainderText = _ApplyCharacterWidthForCommit(remainder);

    if (!commitText.empty() && consume == 1 && _IsPairedJapaneseBracketComposition())
    {
        // 括号候选开着时接着打字母：这个括号照选中它那样补全或跨过另一半。
        const HRESULT hr = _CommitBracketTextWithPairs(sourceText, !remainder.empty());
        if (FAILED(hr))
        {
            return hr;
        }
    }
    else if (!commitText.empty())
    {
        HRESULT hr = _InsertTextToComposition(commitText);
        if (FAILED(hr))
        {
            hr = _AddComposingAndChar(commitText);
        }
        if (FAILED(hr))
        {
            return hr;
        }
    }

    _HandleCompleteCommitFirst();

    if (remainder.empty())
    {
        _FlushMarkedText();
        return S_OK;
    }

    _StartComposition();
    _engine.PurgeVirtualKey();
    for (const wchar_t ch : remainder)
    {
        _engine.AddVirtualKey(ch);
    }
    const HRESULT hr = _HandleCompositionInputWorker(FANY_IME_NO_REQUEST_ID);
    _FlushMarkedText();
    return hr;
}

HRESULT TextService::_HandleUpdateVoiceComposition(const std::wstring &text)
{
    if (_composing && !_voiceCompositionActive)
    {
        return S_OK; // Keyboard input owns this composition now.
    }
    if (text.empty())
    {
        return S_OK;
    }
    if (!_voiceCompositionActive)
    {
        _engine.PurgeVirtualKey();
        _wordForCreatingWord.clear();
        _pendingCreateWordPreedit.clear();
        _DeleteCandidateList();
        _voiceCompositionActive = true;
    }
    if (!_composing)
    {
        _StartComposition();
    }
    return _AddComposingAndChar(text, true);
}

HRESULT TextService::_HandleCommitVoiceComposition(const std::wstring &text)
{
    if (_composing && !_voiceCompositionActive)
    {
        return S_OK;
    }
    _voiceCompositionActive = false;
    _engine.PurgeVirtualKey();
    _wordForCreatingWord.clear();
    _pendingCreateWordPreedit.clear();
    if (text.empty())
    {
        if (!_composing)
        {
            return S_OK;
        }
        return _HandleCompleteCommitFirst();
    }
    const HRESULT hr = _AddCharAndFinalize(text);
    if (FAILED(hr))
    {
        return hr;
    }
    return _HandleCompleteCommitFirst();
}

HRESULT TextService::_HandleCancelVoiceComposition()
{
    if (!_voiceCompositionActive)
    {
        return S_OK;
    }
    _voiceCompositionActive = false;
    _engine.PurgeVirtualKey();
    return _HandleCancel();
}

HRESULT TextService::_HandleCompositionInput(WCHAR wch, std::uint64_t requestId)
{
    if (_candidatePresenter && _candidateMode != CANDIDATE_INCREMENTAL)
    {
        _HandleCompositionFinalize(FALSE);
    }
    if (!_composing)
    {
        _StartComposition();
    }
    wch = _engine.NormalizeMidSentenceHelpcodeTrigger(wch);
    const size_t previousLength = _engine.GetVirtualKeyLength();
    if (_engine.AddVirtualKey(wch) && _engine.GetVirtualKeyLength() > previousLength)
    {
        _toggleImeFallbackBuffer.push_back(wch);
    }
    return _HandleCompositionInputWorker(requestId);
}

HRESULT TextService::_HandleCompositionInputWorker(std::uint64_t requestId, bool pageRestored)
{
    HRESULT hr = S_OK;
    std::wstring readingStr;
    BOOL isWildcardIncluded = FALSE;
    const bool hasReading = _engine.GetReadingString(readingStr, &isWildcardIncluded);

    if (hasReading)
    {
        std::vector<size_t> preeditCaretMap;
        const std::string &preeditStyle = GlobalSettings::getTsfPreeditStyle();
        if (preeditStyle == GlobalSettings::TsfPreeditStyle::Empty)
        {
            _pendingCreateWordPreedit.clear();
            readingStr.clear();
        }
        else if (preeditStyle == GlobalSettings::TsfPreeditStyle::Pinyin)
        {
            bool gotServerPreedit = false;
            if (!_pendingCreateWordPreedit.empty())
            {
                readingStr = std::move(_pendingCreateWordPreedit);
                _pendingCreateWordPreedit.clear();
                gotServerPreedit = true;
            }
            else if (requestId != FANY_IME_NO_REQUEST_ID)
            {
                const ServerReply reply = _TryReadReply(requestId);
                if (reply.msgType == FanyImeReplyType::TransportUnavailable)
                {
                    return static_cast<HRESULT>(0x8007006Du);
                }
                if (reply.msgType == FanyImeReplyType::Preedit)
                {
                    readingStr = reply.text;
                    gotServerPreedit = true;
                }
            }
            if (gotServerPreedit)
            {
                FanyImePreeditCaretMap::Decode(readingStr, preeditCaretMap);
            }
            else if (!_wordForCreatingWord.empty())
            {
                readingStr = _wordForCreatingWord + readingStr;
            }
        }
        else
        {
            _pendingCreateWordPreedit.clear();
            if (!_wordForCreatingWord.empty())
            {
                readingStr = _wordForCreatingWord + readingStr;
            }
        }

        // 日语（含 R 临时日语）的行内预编辑在本地按 input.japanese_inline_style 排版（随策略下发的样式位），
        // 与候选窗预编辑各自独立。
        const std::wstring &raw = _engine.GetKeystrokeBuffer();
        const bool fullJapanese = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
        japanese::PreeditRange confirmed;
        const bool japanesePreedit =
            preeditStyle != GlobalSettings::TsfPreeditStyle::Empty &&
            FanyImeTemporaryJapanese::IsMode(fullJapanese, GetTemporaryJapanesePolicy(), raw.data(), raw.size());
        if (japanesePreedit)
        {
            const auto policy = GetTemporaryJapanesePolicy();
            auto formatted = japanese::FormatJapanesePreedit(
                std::string(raw.begin(), raw.end()), !fullJapanese, _wordForCreatingWord,
                FanyImeTemporaryJapanese::InlineStyle(policy), (policy & FanyImeTemporaryJapanese::JisKana) != 0,
                (policy & FanyImeTemporaryJapanese::EditByKana) != 0);
            confirmed = formatted.confirmed;
            readingStr = std::move(formatted.text);
            preeditCaretMap = std::move(formatted.caret);
        }

        const size_t preeditPrefixLength =
            preeditStyle == GlobalSettings::TsfPreeditStyle::Empty ? 0 : _wordForCreatingWord.size();
        _engine.SetRenderedPreedit(readingStr, preeditPrefixLength, std::move(preeditCaretMap));
        const size_t displayCaret = _engine.GetRenderedCaretPosition();

        hr = _AddComposingAndChar(readingStr);
        if (FAILED(hr))
        {
            return hr;
        }
        // A partially selected word already owns part of the range. With the setting off (the default)
        // unselected spelling stays in the document when the user leaves, as most input methods do.
        _spellingPreview =
            Global::DiscardSpellingOnBlurEnabled.load(std::memory_order_relaxed) && _wordForCreatingWord.empty();
        _markedCaret = (std::min)(displayCaret, _compositionText.size());
        // macOS：参考实现给整段套「日语待定」显示属性、已选的那段套「已转换」属性；这里交给宿主的 marked text
        // 分成两种下划线（见 TextClient::SetMarkedText）。
        if (japanesePreedit)
            _markedConfirmed = confirmed;
    }

    // GetCandidateList：候选由 server 生成，本地只有一项「按键缓冲」作为镜像，所以总会建候选会话。
    hr = _CreateAndStartCandidate();
    if (SUCCEEDED(hr))
    {
        // CompositionRestored already publishes the page with its previous selection.
        // Sending ShowCandidate again would rebuild it at page zero.
        if (pageRestored && _candidateUiSessionActive)
        {
            _FlushMarkedText();
            _MoveCandidateUiSession();
        }
        else
            _NotifyCandidateUI();
    }
    (void)isWildcardIncluded;
    return hr;
}

HRESULT TextService::_CreateAndStartCandidate()
{
    if (_candidateMode == CANDIDATE_NONE && _candidatePresenter)
    {
        _candidatePresenter = false;
        _EndCandidateUiSession();
        _candidateMode = CANDIDATE_NONE;
        _isCandidateWithWildcard = FALSE;
    }
    if (!_candidatePresenter)
    {
        _candidatePresenter = true;
        _candidateMode = CANDIDATE_INCREMENTAL;
        _isCandidateWithWildcard = FALSE;
        // _StartCandidateList：BeginUIElement，记下组合位置（Global::Point）。
        _candidateUiSessionActive = false;
        _hasSentCaretPoint = false;
    }
    return S_OK;
}

HRESULT TextService::_HandleCompositionFinalize(BOOL isCandidateList)
{
    // 参考实现：isCandidateList 时取 presenter 的选中项（本地镜像就是按键缓冲本身）上屏。
    if (isCandidateList && _candidatePresenter)
    {
        const std::wstring candidate = _engine.GetKeystrokeBuffer();
        if (!candidate.empty())
        {
            const HRESULT hr = _AddCharAndFinalize(_ApplyCharacterWidthForCommit(candidate));
            if (FAILED(hr))
            {
                return hr;
            }
        }
    }
    _HandleCancel();
    return S_OK;
}

HRESULT TextService::_HandleCompositionConvert(BOOL isWildcardSearch)
{
    // GetCandidateList 总有一项：重建候选会话为 ORIGINAL 模式。
    if (_candidatePresenter)
    {
        _candidatePresenter = false;
        _EndCandidateUiSession();
        _candidateMode = CANDIDATE_NONE;
        _isCandidateWithWildcard = FALSE;
    }
    _candidatePresenter = true;
    _candidateMode = CANDIDATE_ORIGINAL;
    _isCandidateWithWildcard = isWildcardSearch;
    _candidateUiSessionActive = false;
    _NotifyCandidateUI();
    return S_OK;
}

HRESULT TextService::_ApplyCreatingWordPayload(const CreatingWordPayload &payload, bool pageRestored)
{
    _wordForCreatingWord = payload.word;
    _toggleImeFallbackBuffer = payload.remaining_raw;
    _pendingCreateWordPreedit.clear();
    if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin)
    {
        _pendingCreateWordPreedit = payload.display_preedit;
    }

    _engine.PurgeVirtualKey();
    for (const wchar_t ch : payload.remaining_raw)
    {
        _engine.AddVirtualKey(ch);
    }

    if (payload.has_caret)
    {
        const long long target = static_cast<long long>(payload.caret);
        const long long caret = static_cast<long long>(_engine.GetCaretPosition());
        const long long length = static_cast<long long>(_engine.GetVirtualKeyLength());
        if (target >= 0 && target <= length && target != caret)
        {
            _engine.MoveCaret(static_cast<int>(target - caret));
        }
    }

    if (_engine.GetVirtualKeyLength() == 0)
    {
        _pendingCreateWordPreedit.clear();
        if (payload.word.empty())
        {
            _HandleCancel();
            return S_OK;
        }
        if (GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Empty)
        {
            _engine.SetRenderedPreedit(std::wstring{}, 0);
            return S_OK;
        }
        _engine.SetRenderedPreedit(payload.word, payload.word.size());
        if (!_composing)
        {
            _StartComposition();
        }
        return _AddComposingAndChar(payload.word);
    }
    if (!_composing)
    {
        _StartComposition();
    }
    return _HandleCompositionInputWorker(FANY_IME_NO_REQUEST_ID, pageRestored);
}

HRESULT TextService::_HandleApplyCompositionRestore(const std::wstring &payload)
{
    CreatingWordPayload parsed;
    if (!ParseCreatingWordPayload(payload, parsed))
    {
        return S_OK;
    }
    return _ApplyCreatingWordPayload(parsed, true);
}

HRESULT TextService::_HandleCompositionBackspace(std::uint64_t requestId)
{
    HRESULT workerResult = S_OK;
    if (!_composing)
    {
        return S_OK;
    }
    const size_t vKeyLen = _engine.GetVirtualKeyLength();
    if (!_toggleImeFallbackBuffer.empty())
    {
        _toggleImeFallbackBuffer.pop_back();
    }

    const size_t retreatCaret = _engine.GetCaretPosition();
    if (!_wordForCreatingWord.empty() && SupportsCompositionRestore() && requestId != FANY_IME_NO_REQUEST_ID)
    {
        const ServerReply reply = _TryReadReply(requestId);
        if (reply.msgType == FanyImeReplyType::CompositionRestored)
        {
            CreatingWordPayload payload;
            if (ParseCreatingWordPayload(reply.text, payload))
            {
                workerResult = _ApplyCreatingWordPayload(payload);
                if (!_composing)
                {
                    _backspaceHoldArmed = true;
                }
                return workerResult;
            }
        }
        if (reply.msgType != FanyImeReplyType::TransportUnavailable &&
            (retreatCaret == 0 || (reply.msgType != FanyImeReplyType::Normal &&
                                   reply.msgType != FanyImeReplyType::NormalVerbatim)))
        {
            requestId = FANY_IME_NO_REQUEST_ID;
        }
    }

    if (vKeyLen)
    {
        _engine.RemoveVirtualKeyBeforeCaret();
        if (_engine.GetVirtualKeyLength())
        {
            workerResult = _HandleCompositionInputWorker(requestId);
        }
        else
        {
            _backspaceHoldArmed = true;
            _HandleCancel();
        }
    }
    return workerResult;
}

HRESULT TextService::_HandleCompositionBackspaceSegment(std::uint64_t requestId)
{
    if (!_composing)
    {
        return S_OK;
    }
    if (SupportsCompositionRestore() && requestId != FANY_IME_NO_REQUEST_ID)
    {
        const ServerReply reply = _TryReadReply(requestId);
        if (reply.msgType == FanyImeReplyType::CompositionRestored)
        {
            CreatingWordPayload payload;
            if (ParseCreatingWordPayload(reply.text, payload))
            {
                const HRESULT workerResult = _ApplyCreatingWordPayload(payload);
                if (!_composing)
                {
                    _backspaceHoldArmed = true;
                }
                return workerResult;
            }
        }
        return _HandleCompositionBackspace(FANY_IME_NO_REQUEST_ID);
    }
    return _HandleCompositionBackspace(requestId);
}

HRESULT TextService::_HandleCompositionDelete(std::uint64_t requestId)
{
    HRESULT workerResult = S_OK;
    if (!_composing)
    {
        return S_OK;
    }
    const size_t caret = _engine.GetCaretPosition();
    const BOOL removed = _engine.RemoveVirtualKeyAtCaret();
    if (removed && caret < _toggleImeFallbackBuffer.size())
    {
        _toggleImeFallbackBuffer.erase(caret, 1);
    }
    if (removed)
    {
        if (_engine.GetVirtualKeyLength())
        {
            workerResult = _HandleCompositionInputWorker(requestId);
        }
        else
        {
            _HandleCancel();
        }
    }
    return workerResult;
}

HRESULT TextService::_HandleCompositionArrowKey(KEYSTROKE_FUNCTION keyFunction, std::uint64_t requestId)
{
    (void)requestId;
    if (keyFunction == FUNCTION_MOVE_LEFT || keyFunction == FUNCTION_MOVE_RIGHT)
    {
        _engine.MoveCaret(keyFunction == FUNCTION_MOVE_LEFT ? -1 : 1);
        (void)_SetCompositionCaretSelection();
        return S_OK;
    }
    if (keyFunction == FUNCTION_MOVE_HOME || keyFunction == FUNCTION_MOVE_END)
    {
        _engine.MoveCaretToEdge(keyFunction == FUNCTION_MOVE_END);
        (void)_SetCompositionCaretSelection();
        return S_OK;
    }
    // 翻页 / 高亮：候选窗由 server 画、server 维护分页（AdviseUIChangedByArrowKey 只动本地镜像）。
    return S_OK;
}

HRESULT TextService::_SetCompositionCaretSelection()
{
    if (!_composing)
    {
        return S_OK;
    }
    _markedCaret = (std::min)(_engine.GetRenderedCaretPosition(), _compositionText.size());
    _markedTextDirty = true;
    return S_OK;
}

HRESULT TextService::_HandleCompositionArrowKeySegment(KEYSTROKE_FUNCTION keyFunction, std::uint64_t requestId)
{
    if (!_composing)
    {
        return S_OK;
    }
    const bool candidateArrow =
        keyFunction == FUNCTION_MOVE_LEFT_CANDIDATE || keyFunction == FUNCTION_MOVE_RIGHT_CANDIDATE;
    const KEYSTROKE_FUNCTION singleStepFunction =
        keyFunction == FUNCTION_MOVE_LEFT_SEGMENT || keyFunction == FUNCTION_MOVE_LEFT_CANDIDATE ? FUNCTION_MOVE_LEFT
                                                                                                 : FUNCTION_MOVE_RIGHT;
    if (SupportsCompositionRestore() && requestId != FANY_IME_NO_REQUEST_ID)
    {
        const ServerReply reply = _TryReadReply(requestId);
        if (reply.msgType == FanyImeReplyType::CompositionRestored)
        {
            CreatingWordPayload payload;
            if (ParseCreatingWordPayload(reply.text, payload))
            {
                const long long length = static_cast<long long>(_engine.GetVirtualKeyLength());
                const long long target = payload.has_caret ? static_cast<long long>(payload.caret) : length;
                const long long caret = static_cast<long long>(_engine.GetCaretPosition());
                if (target >= 0 && target <= length && target != caret)
                {
                    _engine.MoveCaret(static_cast<int>(target - caret));
                }
                return _SetCompositionCaretSelection();
            }
        }
        if (candidateArrow)
        {
            return S_OK;
        }
        return _HandleCompositionArrowKey(singleStepFunction, FANY_IME_NO_REQUEST_ID);
    }
    return _HandleCompositionArrowKey(singleStepFunction, requestId);
}

HRESULT TextService::_HandleDirectPunctuation(UINT code, WCHAR wch, std::uint64_t requestId,
                                              const std::wstring &prefetchedText)
{
    // _RequestDirectPunctuationEditSession → CPunctuationCommitEditSession
    return _HandleCompositionPunctuation(code, wch, requestId, prefetchedText);
}

HRESULT TextService::_HandleCompositionPunctuation(UINT code, WCHAR wch, std::uint64_t requestId,
                                                   const std::wstring &prefetchedText)
{
    HRESULT hr = S_OK;
    std::wstring pendingPunctuationCommitText = prefetchedText;
    const bool hasPendingPunctuationCommitText = !pendingPunctuationCommitText.empty();
    std::wstring punctuationStr;
    if (hasPendingPunctuationCommitText)
    {
        punctuationStr = std::move(pendingPunctuationCommitText);
    }
    else if (code == VK_DECIMAL)
    {
        punctuationStr = L".";
    }

    if (!hasPendingPunctuationCommitText && _candidateMode != CANDIDATE_NONE && _candidatePresenter)
    {
        if (Global::CommitWithHighlightedCandPunc.count(wch) > 0)
        {
            const ServerReply reply = _TryReadCommitReply(requestId);
            if (reply.msgType == FanyImeReplyType::TransportUnavailable)
            {
                return kHrCommitReplyAmbiguous;
            }
            if (reply.msgType == FanyImeReplyType::CommitExactText)
            {
                punctuationStr = reply.text;
            }
            else if (reply.msgType != FanyImeReplyType::Normal && reply.msgType != FanyImeReplyType::NormalVerbatim)
            {
                return S_OK;
            }
            else
            {
                const std::wstring &candidate = reply.text;
                const WCHAR preceding = candidate.empty() ? _GetPrecedingCharForSmartPunctuation() : candidate.back();
                if (code == VK_DECIMAL || code == VK_DIVIDE || wch == L'-' || wch == L'+')
                {
                    punctuationStr = candidate + (code == VK_DECIMAL ? L'.' : wch);
                }
                else
                {
                    const std::wstring resolved = _ResolveSmartPunctuation(wch, preceding);
                    punctuationStr = candidate + (resolved.empty() ? std::wstring(1, wch) : resolved);
                }
            }
        }
    }

    if (!hasPendingPunctuationCommitText && punctuationStr.empty() && code != VK_DECIMAL)
    {
        const WCHAR preceding = _GetPrecedingCharForSmartPunctuation();
        punctuationStr = _ResolveSmartPunctuation(wch, preceding);
    }

    bool pairedPunctuationEnabled =
        Global::PairedPunctuationEnabled.load(std::memory_order_relaxed) &&
        !(_client && Global::IsPairedPunctuationExcludedProcess(_client->BundleIdentifier()));
    if (pairedPunctuationEnabled && !_composing && _candidateMode == CANDIDATE_NONE)
    {
        const WCHAR stepOver = GetPairedPunctuationStepOverCandidate(wch, punctuationStr);
        if (_TryStepOverPairedPunctuation(stepOver))
        {
            return S_OK;
        }
    }

    // 移不动光标的宿主按没开成对标点处理：不补另一半，引号照旧左右交替。
    if (pairedPunctuationEnabled && !punctuationStr.empty() && _client != nullptr)
    {
        const WCHAR last = punctuationStr.back();
        if ((_GetPairedPunctuationClosingFor(last) != 0 || last == L'”' || last == L'’') && !_client->CanMoveCaret())
        {
            pairedPunctuationEnabled = false;
        }
    }

    if (pairedPunctuationEnabled && !punctuationStr.empty())
    {
        if (wch == L'"' && punctuationStr.back() == L'”')
        {
            punctuationStr.back() = L'“';
        }
        else if (wch == L'\'' && punctuationStr.back() == L'’')
        {
            punctuationStr.back() = L'‘';
        }
    }

    if (punctuationStr.size() >= 2 && _IsPairedJapaneseBracketComposition())
    {
        // 括号候选开着时打标点：高亮的括号和标点一起上屏，这个括号也有自己的另一半，下面只看末尾一个字的处理顾不到。
        const bool lastOpensPair = _GetPairedPunctuationClosingFor(punctuationStr.back()) != 0;
        const WCHAR beforeLast = !lastOpensPair && CompositionEngine::IsSmartPunctuationChinese(punctuationStr.back())
                                     ? punctuationStr[punctuationStr.size() - 2]
                                     : 0;
        hr = _CommitBracketTextWithPairs(punctuationStr, /*compositionFollows=*/false);
        if (FAILED(hr))
        {
            return hr;
        }
        if (lastOpensPair)
        {
            _engine.BalanceNestPairAfterAutoClose(wch);
        }
        _NoteCommittedChinesePunctuation(punctuationStr, lastOpensPair, beforeLast);
        return S_OK;
    }

    const WCHAR pairedOpening = punctuationStr.empty() ? 0 : punctuationStr.back();
    const WCHAR pairedClosing = pairedPunctuationEnabled ? _GetPairedPunctuationClosingFor(pairedOpening) : 0;
    if (pairedClosing != 0)
    {
        punctuationStr.push_back(pairedClosing);
    }

    WCHAR beforeChar = 0;
    if (pairedClosing == 0 && !punctuationStr.empty() &&
        CompositionEngine::IsSmartPunctuationChinese(punctuationStr.back()))
    {
        const size_t punctuationIndex = punctuationStr.size() - 1;
        beforeChar = punctuationIndex >= 1 ? punctuationStr[punctuationIndex - 1] : _GetPrecedingDocumentChar();
    }

    const bool hasActiveComposition = _composing;
    std::wstring punctuationCommitText =
        hasActiveComposition ? BuildPunctuationCommitText(_wordForCreatingWord, punctuationStr) : punctuationStr;
    // 全角输入：键盘提交的文字（含补出的标点）转全角；语音与外部插入不经过这里。
    punctuationCommitText = _ApplyCharacterWidthForCommit(punctuationCommitText);
    _wordForCreatingWord.clear();
    _pendingCreateWordPreedit.clear();

    if (hasActiveComposition)
    {
        hr = _InsertTextToComposition(punctuationCommitText);
        if (FAILED(hr))
        {
            hr = _AddComposingAndChar(punctuationCommitText);
        }
        if (FAILED(hr))
        {
            return hr;
        }
    }
    else
    {
        hr = _AddCharAndFinalize(punctuationCommitText);
        if (FAILED(hr))
        {
            return hr;
        }
    }

    if (hasActiveComposition)
    {
        _HandleCompleteCommitFirst();
    }
    else
    {
        _HandleComplete();
    }
    if (pairedClosing != 0)
    {
        _engine.BalanceNestPairAfterAutoClose(wch);
        _InvalidateSmartPunctuationShadow();
        _PushPairedPunctuation(pairedOpening, pairedClosing);
        _QueuePairedPunctuationCaretMove(-1);
    }
    _NoteCommittedChinesePunctuation(punctuationStr, pairedClosing != 0, beforeChar);
    return S_OK;
}

HRESULT TextService::_HandleCompositionDoubleSingleByte(WCHAR wch)
{
    if (wch < 0x20 || wch > 0x7E)
    {
        return S_OK;
    }
    const WCHAR fullWidth = Global::FullWidthCharTable[wch - 0x20];
    const HRESULT hr = _AddCharAndFinalize(std::wstring(1, fullWidth));
    if (FAILED(hr))
    {
        return hr;
    }
    _HandleCancel();
    return S_OK;
}

// ---------------------------------------------------------------------------------------------------
// CandidateListUIPresenter.cpp 的处理函数
// ---------------------------------------------------------------------------------------------------

HRESULT TextService::_HandleCandidateFinalize(std::uint64_t requestId, const std::wstring &prefetchedText)
{
    HRESULT hr = S_OK;
    const size_t keystrokeBufLen = _engine.GetVirtualKeyLength();
    const std::wstring pendingCommitCandidate = _ApplyCharacterWidthForCommit(prefetchedText);
    // 选定的日语括号是 server 给的文字，不是打出来的标点键：先结束只装着括号键的组合，再走标点上屏那条路，
    // 成对记录、文档前瞻、智能标点状态和光标移动都留在一处。
    const bool pairedJapaneseBracket = _IsPairedJapaneseBracketComposition() && keystrokeBufLen == 1;
    const auto commitJapaneseBracketCandidate = [&](const std::wstring &commitText) -> HRESULT {
        const HRESULT cancelResult = _HandleCancel();
        if (FAILED(cancelResult))
            return cancelResult;
        return _HandleCompositionPunctuation(0, 0, requestId, commitText);
    };

    if (keystrokeBufLen)
    {
        if (!pendingCommitCandidate.empty())
        {
            if (pairedJapaneseBracket && pendingCommitCandidate.size() == 1)
            {
                return commitJapaneseBracketCandidate(pendingCommitCandidate);
            }
            if (pendingCommitCandidate.find(L'\n') != std::wstring::npos)
            {
                return _CommitMultilineCandidate(pendingCommitCandidate);
            }
            hr = _InsertTextToComposition(pendingCommitCandidate);
            if (FAILED(hr))
            {
                hr = _AddComposingAndChar(pendingCommitCandidate);
            }
            if (FAILED(hr))
            {
                return hr;
            }
            _HandleCompleteCommitFirst();
            return hr;
        }

        const ServerReply reply = _TryReadCommitReply(requestId);
        if (reply.msgType == FanyImeReplyType::TransportUnavailable)
        {
            return kHrCommitReplyAmbiguous;
        }
        if (reply.msgType == FanyImeReplyType::OutofRange)
        {
            return hr;
        }
        else if (pairedJapaneseBracket && reply.text.size() == 1 &&
                 (reply.msgType == FanyImeReplyType::CommitExactText || reply.msgType == FanyImeReplyType::Normal))
        {
            return commitJapaneseBracketCandidate(reply.text);
        }
        else if (reply.msgType == FanyImeReplyType::Normal || reply.msgType == FanyImeReplyType::NormalVerbatim)
        {
            _wordForCreatingWord.clear();
            _pendingCreateWordPreedit.clear();
            const std::wstring commitText =
                reply.msgType == FanyImeReplyType::NormalVerbatim ? reply.text : _ApplyCharacterWidthForCommit(reply.text);
            if (commitText.find(L'\n') != std::wstring::npos)
            {
                return _CommitMultilineCandidate(commitText);
            }
            hr = _InsertTextToComposition(commitText);
            if (FAILED(hr))
            {
                hr = _AddComposingAndChar(commitText);
            }
            if (FAILED(hr))
            {
                return hr;
            }
        }
        else if (reply.msgType == FanyImeReplyType::NeedToCreateWord)
        {
            CreatingWordPayload payload;
            if (ParseCreatingWordPayload(reply.text, payload))
            {
                (void)_ApplyCreatingWordPayload(payload);
            }
            return hr;
        }
    }

    _HandleCompleteCommitFirst();
    return hr;
}

HRESULT TextService::_HandleCandidateFinalizeForVKReturn()
{
    HRESULT hr = S_OK;
    WCHAR committedLastChar = 0;
    const std::wstring &rawBuffer = _engine.GetKeystrokeBuffer();
    const bool fullJapanese = Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed);
    std::wstring commitSource = _wordForCreatingWord + rawBuffer;
    if (FanyImeTemporaryJapanese::KanaEnterCommit(fullJapanese, GetTemporaryJapanesePolicy(), rawBuffer.data(),
                                                  rawBuffer.size()))
    {
        // 行内显示的是假名，按键缓冲里还是罗马字：回车上屏看到的读音，包括已经选定的前缀。
        commitSource =
            japanese::FormatKanaCommit(std::string(rawBuffer.begin(), rawBuffer.end()), !fullJapanese, _wordForCreatingWord);
    }
    const std::wstring commitText = _ApplyCharacterWidthForCommit(commitSource);
    _wordForCreatingWord.clear();
    _pendingCreateWordPreedit.clear();
    if (!commitText.empty())
    {
        hr = _AddComposingAndChar(commitText);
        if (FAILED(hr))
        {
            return hr;
        }
        committedLastChar = commitText.back();
    }
    _HandleComplete();
    // 中英文间加空格可能在上屏的原文后面补了一个空格（光标右边紧挨着汉字时），那时光标左边是空格。
    if (committedLastChar != 0 && _chineseAsciiSpacingMemory.valid && _chineseAsciiSpacingMemory.lastUnit != 0)
    {
        committedLastChar = _chineseAsciiSpacingMemory.lastUnit;
    }
    if (committedLastChar != 0)
    {
        _smartPunctuationShadowChar = committedLastChar;
        _smartPunctuationShadowValid = true;
    }
    return hr;
}

HRESULT TextService::_HandleCandidateArrowKey(KEYSTROKE_FUNCTION keyFunction, std::uint64_t requestId)
{
    (void)keyFunction;
    (void)requestId;
    // AdviseUIChangedByArrowKey 只移动本地镜像的选择；候选窗与分页都在 server。
    return S_OK;
}

HRESULT TextService::_HandleDeferredApplicationText(WCHAR wch)
{
    // CDeferredApplicationTextEditSession：排在队列里、按投影是英文的可打印键，按原样写进文档。
    if (wch == L'\0' || _client == nullptr)
    {
        return E_INVALIDARG;
    }
    _client->InsertText(std::wstring(1, wch));
    return S_OK;
}

HRESULT TextService::_HandleSmartPunctuation(WCHAR wch, KEYSTROKE_FUNCTION function)
{
    // _RequestSmartPunctuationEditSession；主线程上直接执行。
    if (_client == nullptr)
    {
        return E_FAIL;
    }
    const HRESULT hr = _ExecuteSmartPunctuationAction(wch, function);
    _FlushMarkedText();
    return hr;
}

// ---------------------------------------------------------------------------------------------------
// 组合（Composition.cpp / EndComposition.cpp / StartComposition.cpp）
// ---------------------------------------------------------------------------------------------------

void TextService::_StartComposition()
{
    if (_composing)
    {
        return;
    }
    _composing = true;
    _compositionText.clear();
    _markedCaret = 0;
    _markedConfirmed = {};
    _markedTextDirty = false;
    _BumpCompositionEpoch();
}

HRESULT TextService::_AddComposingAndChar(const std::wstring &text, bool voicePreview)
{
    _voiceCompositionActive = voicePreview;
    _spellingPreview = false;
    if (!_composing)
    {
        _StartComposition();
    }
    _compositionText = text;
    _markedCaret = _compositionText.size();
    _markedConfirmed = {};
    _markedTextDirty = true;
    return S_OK;
}

HRESULT TextService::_AddCharAndFinalize(const std::wstring &text)
{
    _voiceCompositionActive = false;
    if (_composing)
    {
        const HRESULT hr = _SetCompositionTextAndSelection(text);
        if (SUCCEEDED(hr))
        {
            return hr;
        }
    }
    if (_client == nullptr)
    {
        return E_FAIL;
    }
    // Direct write with no composition never reaches _TerminateComposition, so the Chinese/ASCII spacing for
    // its two edges is decided here, against the text around the selection it replaces.
    const bool spacing = _IsChineseAsciiSpacingActive();
    const std::wstring written = spacing ? _ApplyChineseAsciiSpacing(text) : text;
    _client->InsertText(written);
    // 没有组合时直接写进文档：第三个上屏出口，在这里计数。
    MsimeStats::QueueStatisticsEvent(MsimeStats::ClassifyText(written.c_str(), written.size()));
    if (spacing)
        _RememberChineseAsciiSpacingText(written);
    else
        _ForgetChineseAsciiSpacingMemory();
    return S_OK;
}

HRESULT TextService::_InsertTextToComposition(const std::wstring &text)
{
    _voiceCompositionActive = false;
    _spellingPreview = false;
    if (!_composing)
    {
        return E_FAIL;
    }
    _compositionText = text;
    _markedCaret = _compositionText.size();
    _markedConfirmed = {};
    _markedTextDirty = true;
    return S_OK;
}

HRESULT TextService::_SetCompositionTextAndSelection(const std::wstring &text)
{
    return _InsertTextToComposition(text);
}

HRESULT TextService::_CommitMultilineCandidate(const std::wstring &text)
{
    if (_composing)
    {
        _compositionText.clear();
        _TerminateComposition();
    }
    _ClearCreatingWordState();
    _DeleteCandidateList();
    if (_client == nullptr)
    {
        return E_FAIL;
    }
    // 参考实现逐行提交（CRLF）是为 Chromium 系宿主；macOS 的文本系统用 \n，整段一次写入即可。
    _client->InsertText(text);
    MsimeStats::QueueStatisticsEvent(MsimeStats::ClassifyText(text.c_str(), text.size()));
    // 多行快捷短语按用户写好的原样上屏，不补空格；只记下它的结尾给下一次上屏判断左边。
    _RememberChineseAsciiSpacingText(text);
    return S_OK;
}

void TextService::_RemoveDummyCompositionForComposing()
{
    if (_composing)
    {
        _compositionText.clear();
        _markedCaret = 0;
        _markedConfirmed = {};
        _markedTextDirty = true;
    }
}

void TextService::_TerminateComposition(bool hostEnded)
{
    if (!_composing)
    {
        return;
    }
    const std::wstring text = std::move(_compositionText);
    const bool discardVoicePreview = _voiceCompositionActive;
    _composing = false;
    _compositionText.clear();
    _markedCaret = 0;
    _markedConfirmed = {};
    _markedTextDirty = false;
    _voiceCompositionActive = false;
    _spellingPreview = false;
    _BumpCompositionEpoch();
    if (_client == nullptr)
    {
        return;
    }
    if (discardVoicePreview)
    {
        _ForgetChineseAsciiSpacingMemory();
        _client->ClearMarkedText();
        return;
    }
    if (text.empty())
    {
        // 取消或已清空的组合：什么都没写进文档，中英文间加空格的记录保持原样。
        _client->ClearMarkedText();
        return;
    }
    // 中英文间加空格：只在主动上屏时补（候选、回车上屏原文、切换中英文）。hostEnded 表示宿主或焦点离开替用户
    // 结束了组合，那不是用户要上屏的时刻，文字原样留下，后备记录也不再可信。
    // 上屏文字都很短（管道一帧放得下的候选）。比这还长的组合不补，也不知道它的结尾，记录作废。
    constexpr size_t kMaxSpacedUnits = 1024;
    std::wstring written = text;
    if (hostEnded || !_IsChineseAsciiSpacingActive() || text.size() > kMaxSpacedUnits)
    {
        _ForgetChineseAsciiSpacingMemory();
    }
    else
    {
        // 和其余上屏路径一样整段替换组合，宿主按一次上屏处理；光标落在补出来的尾随空格之后。
        written = _ApplyChineseAsciiSpacing(text);
        _RememberChineseAsciiSpacingText(written);
    }
    // _CaptureCompositionStats：只有主动上屏才计数。宿主或焦点离开替用户结束的组合留在文档里，但不是用户上屏的。
    if (!hostEnded)
        MsimeStats::QueueStatisticsEvent(MsimeStats::ClassifyText(written.c_str(), written.size()));
    _client->InsertText(written);
}

void TextService::_EndCompositionOnBlur()
{
    // 参考实现里这是宿主替用户结束组合（OnCompositionTerminated、EndComposition 的 discardPreview）：标成可丢弃
    // 拼音（InlinePreview::Spelling）的组合删掉，其余的文字原样留在文档里，都不补中英文间的空格。
    const bool discardSpelling = _spellingPreview;
    _toggleImeFallbackBuffer.clear();
    _wordForCreatingWord.clear();
    _pendingCreateWordPreedit.clear();
    if (discardSpelling)
    {
        _RemoveDummyCompositionForComposing();
    }
    _DeleteCandidateList();
    _TerminateComposition(/*hostEnded=*/true);
}

// ---------------------------------------------------------------------------------------------------
// 中英文间加空格（Composition.cpp）
//
// 上屏文字与文档前后文字的交界在前端这里补，因为只有这里看得见文档：光标被鼠标挪走、直接敲进宿主的
// 空格和回车、带标点上屏，Server 一样都看不到。规则在 engine/contracts/chinese_ascii_spacing.h。
// ---------------------------------------------------------------------------------------------------

bool TextService::_IsChineseAsciiSpacingActive() const
{
    // 日语模式和注音方案不补，和 Server 的 SchemeAllowsChineseAsciiSpacing 一致。
    // macOS：前端没有 ZhuyinSchemeChanged 的同步，直接读 Server 的当前方案（与 _OnKeyDown 的注音判断相同）。
    return Global::ChineseAsciiSpacingEnabled.load(std::memory_order_relaxed) &&
           !Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed) &&
           GetConfiguredActiveInputScheme() != SchemeType::Zhuyin;
}

FanyImeChineseAsciiSpacing::Neighbor TextService::_ReadChineseAsciiSpacingNeighbor(bool before)
{
    namespace Spacing = FanyImeChineseAsciiSpacing;
    Spacing::Neighbor neighbor;
    if (_client == nullptr)
    {
        return neighbor;
    }
    // macOS：std::wstring 是 UTF-32，一个字符就是一个码点，不用像参考实现那样读两个单元凑代理对。
    std::wstring text;
    if (!_client->ReadTextBesideCaret(before, 1, text))
    {
        // 宿主不给读（终端一类、或不暴露文档的输入框）：Unavailable，左边退回后备记录。
        return neighbor;
    }
    if (text.empty())
    {
        neighbor.read = Spacing::NeighborRead::DocumentEdge;
        return neighbor;
    }
    neighbor.read = Spacing::NeighborRead::Known;
    neighbor.cls = before ? Spacing::LastClass(text.data(), text.size()) : Spacing::FirstClass(text.data(), text.size());
    return neighbor;
}

FanyImeChineseAsciiSpacing::Padding TextService::_DecideChineseAsciiSpacing(std::wstring_view text)
{
    namespace Spacing = FanyImeChineseAsciiSpacing;
    if (text.empty())
    {
        return {};
    }
    const bool memoryValid =
        _chineseAsciiSpacingMemory.valid && _IsFocusSessionCurrent(_chineseAsciiSpacingMemory.focusToken);
    const Spacing::CharClass left = Spacing::ResolveLeft(_ReadChineseAsciiSpacingNeighbor(true), memoryValid,
                                                         _chineseAsciiSpacingMemory.lastClass);
    const Spacing::CharClass right = Spacing::ResolveRight(_ReadChineseAsciiSpacingNeighbor(false));
    return Spacing::DecidePadding(left, text.data(), text.size(), right);
}

std::wstring TextService::_ApplyChineseAsciiSpacing(const std::wstring &text)
{
    const FanyImeChineseAsciiSpacing::Padding padding = _DecideChineseAsciiSpacing(text);
    if (!padding.before && !padding.after)
    {
        return text;
    }
    std::wstring spaced;
    spaced.reserve(text.size() + 2);
    if (padding.before)
    {
        spaced.push_back(L' ');
    }
    spaced += text;
    if (padding.after)
    {
        spaced.push_back(L' ');
    }
    return spaced;
}

void TextService::_RememberChineseAsciiSpacingText(std::wstring_view written)
{
    if (written.empty())
    {
        return;
    }
    _chineseAsciiSpacingMemory.lastClass = FanyImeChineseAsciiSpacing::LastClass(written.data(), written.size());
    _chineseAsciiSpacingMemory.lastUnit = written.back();
    _chineseAsciiSpacingMemory.valid = true;
    _chineseAsciiSpacingMemory.focusToken = _CaptureFocusSessionToken();
}

void TextService::_ForgetChineseAsciiSpacingMemory()
{
    _chineseAsciiSpacingMemory = {};
}

void TextService::_NoteKeyForChineseAsciiSpacing(UINT code, WCHAR wch, bool isEaten)
{
    switch (code)
    {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_CAPITAL:
        // 修饰键不改文档。
        return;
    case VK_BACK:
    case VK_DELETE:
    case VK_INSERT:
    case VK_RETURN:
    case VK_TAB:
    case VK_ESCAPE:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
        // 组合里吃掉的这些键只改预编辑；交还宿主的会移动光标或改文字，记录不再描述光标左边。
        if (!isEaten)
        {
            _ForgetChineseAsciiSpacingMemory();
        }
        return;
    default:
        break;
    }

    if (isEaten)
    {
        // 吃掉的键进组合或换成标点，真正写进文档时由上屏路径记录。
        return;
    }
    if (wch == 0 || std::iswprint(static_cast<wint_t>(wch)) == 0)
    {
        // Ctrl / Command 组合键（粘贴、撤销……）和功能键：不知道宿主拿它做了什么。
        _ForgetChineseAsciiSpacingMemory();
        return;
    }
    // 透传给宿主的可打印字符就是光标左边的新字符：直接敲的空格让下一次上屏不再补，直接敲的字母数字
    // 让紧接着的汉字补上。
    _chineseAsciiSpacingMemory.lastClass = FanyImeChineseAsciiSpacing::Classify(static_cast<char32_t>(wch));
    _chineseAsciiSpacingMemory.lastUnit = 0;
    _chineseAsciiSpacingMemory.valid = true;
    _chineseAsciiSpacingMemory.focusToken = _CaptureFocusSessionToken();
}

void TextService::_FlushMarkedText()
{
    if (!_markedTextDirty || !_composing || _client == nullptr)
    {
        return;
    }
    _markedTextDirty = false;
    if (_compositionText.empty())
    {
        _client->ClearMarkedText();
        return;
    }
    const size_t caret = (std::min)(_markedCaret, _compositionText.size());
    if (_markedConfirmed.length && _markedConfirmed.start + _markedConfirmed.length <= _compositionText.size())
    {
        _client->SetMarkedTextWithClause(_compositionText, caret, _markedConfirmed.start, _markedConfirmed.length);
        return;
    }
    _client->SetMarkedText(_compositionText, caret);
}

// ---------------------------------------------------------------------------------------------------
// 候选会话（CandidateListUIPresenter：Begin/Update/Move/EndCandidateUiSession）
// ---------------------------------------------------------------------------------------------------

void TextService::_RefreshCaretPoint()
{
    int point[2] = {0, 0};
    if (_client != nullptr && _client->CaretAnchor(point))
    {
        _caretPoint[0] = point[0];
        _caretPoint[1] = point[1];
    }
    else
    {
        _caretPoint[0] = 0;
        _caretPoint[1] = kInvalidCaretY;
    }
}

void TextService::_NotifyCandidateUI()
{
    if (!_candidatePresenter)
    {
        return;
    }
    // 先把组合推给宿主：锚点是组合起点所在的行（_GetTextExt 的范围就是组合）。
    _FlushMarkedText();
    _RefreshCaretPoint();
    _SendShowCandidateWnd();
    _candidateUiSessionActive = true;
}

void TextService::_MoveCandidateUiSession()
{
    if (!_candidateUiSessionActive)
    {
        return;
    }
    _RefreshCaretPoint();
    if (_hasSentCaretPoint && _sentCaretPoint[0] == _caretPoint[0] && _sentCaretPoint[1] == _caretPoint[1])
    {
        return;
    }
    _SendMoveCandidateWnd();
}

void TextService::_EndCandidateUiSession()
{
    if (!_candidateUiSessionActive)
    {
        return;
    }
    _SendHideCandidateWnd();
    _candidateUiSessionActive = false;
    _hasSentCaretPoint = false;
}

// ---------------------------------------------------------------------------------------------------
// 智能标点 / 成对标点（Composition.cpp）
// ---------------------------------------------------------------------------------------------------

std::string TextService::_ForegroundIdentity() const
{
    return _client ? _client->BundleIdentifier() : std::string();
}

WCHAR TextService::_GetPrecedingDocumentChar()
{
    if (_client == nullptr)
    {
        return 0;
    }
    const std::wstring before = _client->TextBeforeCaret(1);
    return before.empty() ? 0 : before.back();
}

int TextService::_GetPrecedingDocumentChars(WCHAR *buffer, int count)
{
    if (_client == nullptr || buffer == nullptr || count <= 0)
    {
        return 0;
    }
    const std::wstring before = _client->TextBeforeCaret(static_cast<size_t>(count));
    const int readCount = static_cast<int>((std::min)(before.size(), static_cast<size_t>(count)));
    for (int i = 0; i < readCount; ++i)
    {
        buffer[i] = before[before.size() - static_cast<size_t>(readCount) + static_cast<size_t>(i)];
    }
    return readCount;
}

WCHAR TextService::_GetFollowingDocumentChar()
{
    if (_client == nullptr)
    {
        return 0;
    }
    const std::wstring after = _client->TextAfterCaret(1);
    return after.empty() ? 0 : after.front();
}

WCHAR TextService::_GetPrecedingCharForSmartPunctuation()
{
    if (_smartPunctuationShadowValid)
    {
        return _smartPunctuationShadowChar;
    }
    return _GetPrecedingDocumentChar();
}

bool TextService::_SmartPunctuationFingerprintMatches(WCHAR beforeChar)
{
    if (beforeChar == 0)
    {
        return true;
    }
    WCHAR buffer[2] = {};
    const int readCount = _GetPrecedingDocumentChars(buffer, 2);
    if (readCount == 0)
    {
        return true;
    }
    if (readCount == 1)
    {
        return false;
    }
    return buffer[0] == beforeChar;
}

WCHAR TextService::_GetPairedPunctuationClosingFor(WCHAR opening)
{
    return FanyPairedPunctuation::ClosingFor(opening);
}

void TextService::_PushPairedPunctuation(WCHAR opening, WCHAR closing, bool requiresReadback)
{
    if (opening == 0 || closing == 0)
    {
        return;
    }
    if (_pairedPunctuationStack.size() >= PAIRED_PUNCTUATION_MAX_DEPTH)
    {
        _pairedPunctuationStack.erase(_pairedPunctuationStack.begin());
    }
    PairedPunctuationEntry entry;
    entry.opening = opening;
    entry.closing = closing;
    entry.focusToken = _CaptureFocusSessionToken();
    entry.requiresReadback = requiresReadback;
    _pairedPunctuationStack.push_back(entry);
}

void TextService::_ClearPairedPunctuationStack()
{
    _pairedPunctuationStack.clear();
}

bool TextService::_TryStepOverPairedPunctuation(WCHAR closing)
{
    if (closing == 0 || _pairedPunctuationStack.empty())
    {
        return false;
    }
    const PairedPunctuationEntry top = _pairedPunctuationStack.back();
    if (top.closing != closing || !_IsFocusSessionCurrent(top.focusToken))
    {
        _ClearPairedPunctuationStack();
        return false;
    }
    const WCHAR following = _GetFollowingDocumentChar();
    if (!FanyPairedPunctuation::CanStepOver(closing, following, top.requiresReadback))
    {
        _ClearPairedPunctuationStack();
        return false;
    }
    _pairedPunctuationStack.pop_back();
    _ClearSmartPunctuationAction();
    _InvalidateSmartPunctuationShadow();
    return _QueuePairedPunctuationCaretMove(1);
}

bool TextService::_IsPairedJapaneseBracketComposition()
{
    if (!_composing || !Global::JapaneseInputModeEnabled.load(std::memory_order_relaxed) ||
        !Global::PairedPunctuationEnabled.load(std::memory_order_relaxed) ||
        (_client && Global::IsPairedPunctuationExcludedProcess(_client->BundleIdentifier())))
    {
        return false;
    }
    const std::wstring &buffer = _engine.GetKeystrokeBuffer();
    return !buffer.empty() && FanyImeJapaneseBrackets::IsCandidateKey(static_cast<std::uint32_t>(buffer.front()));
}

bool TextService::_TryOpenPairInPlace(WCHAR opening, WCHAR closing)
{
    // 光标刚好在开括号之后。先确认宿主给读文档，读不到就无从确认光标，也收不回多写的另一半。
    if (_client == nullptr || _client->TextBeforeCaret(1) != std::wstring(1, opening))
    {
        return false;
    }
    _client->InsertText(std::wstring(1, closing));
    if (!_client->MoveCaretNow(-1) || _GetFollowingDocumentChar() != closing)
    {
        // 光标没能停在另一半前面：收回它，免得后面的文字落到括号外。
        if (_client->TextBeforeCaret(1) == std::wstring(1, closing))
            (void)_client->ReplaceTextBeforeCaret(1, L"");
        return false;
    }
    _PushPairedPunctuation(opening, closing, /*requiresReadback=*/true);
    return true;
}

HRESULT TextService::_CommitBracketTextWithPairs(const std::wstring &text, bool compositionFollows)
{
    // 组合里只有那个括号键，先去掉它，光标两侧就都是文档里的文字。
    HRESULT hr = _HandleCancel();
    if (FAILED(hr))
    {
        return hr;
    }
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        const WCHAR ch = text[i];
        const WCHAR closing = _GetPairedPunctuationClosingFor(ch);
        WCHAR trackedClosing = 0;
        if (!_pairedPunctuationStack.empty() && _IsFocusSessionCurrent(_pairedPunctuationStack.back().focusToken))
        {
            trackedClosing = _pairedPunctuationStack.back().closing;
        }
        const WCHAR following = trackedClosing != 0 ? _GetFollowingDocumentChar() : 0;
        if (FanyPairedPunctuation::DecideBracketTextAction(ch, trackedClosing, following) ==
                FanyPairedPunctuation::BracketTextAction::StepOver &&
            _client != nullptr && _client->MoveCaretNow(1))
        {
            _pairedPunctuationStack.pop_back();
            continue;
        }
        if (FanyPairedPunctuation::IsClosing(ch))
        {
            _ClearPairedPunctuationStack();
        }
        // 最后一个字后面没有别的内容，它的另一半可以用普通的（可能走方向键的）光标移动。
        const bool deferCaret = closing != 0 && !compositionFollows && i + 1 == text.size();
        std::wstring written = _ApplyCharacterWidthForCommit(std::wstring(1, ch));
        if (deferCaret)
        {
            written.push_back(closing);
        }
        hr = _AddCharAndFinalize(written);
        if (FAILED(hr))
        {
            return hr;
        }
        if (deferCaret)
        {
            _PushPairedPunctuation(ch, closing);
            _QueuePairedPunctuationCaretMove(-1);
        }
        else if (closing != 0)
        {
            (void)_TryOpenPairInPlace(ch, closing);
        }
    }
    _ClearSmartPunctuationAction();
    _InvalidateSmartPunctuationShadow();
    return S_OK;
}

void TextService::_NoteKeyForPairedPunctuation(UINT code)
{
    if (_pairedPunctuationStack.empty())
    {
        return;
    }
    switch (code)
    {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_CAPITAL:
        return;
    case VK_BACK:
    case VK_DELETE:
    case VK_INSERT:
    case VK_RETURN:
    case VK_ESCAPE:
        _ClearPairedPunctuationStack();
        return;
    case VK_TAB:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
        // 候选开着时这些键移动的是高亮或组合里的光标，文档光标没动。
        if (FanyPairedPunctuation::KeepsPairStackInCandidateSession(code,
                                                                    _composing || _candidateMode != CANDIDATE_NONE))
            return;
        _ClearPairedPunctuationStack();
        return;
    default:
        break;
    }
    if (!_pairedPunctuationStack.empty() && !_IsFocusSessionCurrent(_pairedPunctuationStack.back().focusToken))
    {
        _ClearPairedPunctuationStack();
    }
}

// 参考实现用 SendInput 合成方向键（带 dwExtraInfo 标记，自己的键盘钩子放行）。IMK 客户端没有「设置
// 选区」的接口，TextClient::MoveCaret 在 IMK 层合成方向键（带同样用途的标记）；做不到时清掉成对记录。
bool TextService::_QueuePairedPunctuationCaretMove(int delta)
{
    if (delta == 0 || _client == nullptr)
    {
        return false;
    }
    const bool moved = _client->MoveCaret(delta);
    if (!moved)
    {
        _ClearPairedPunctuationStack();
    }
    _InvalidateSmartPunctuationShadow();
    return moved;
}

void TextService::_ClearSmartPunctuationAction()
{
    _smartPunctuationAction = {};
}

bool TextService::_RewritePrecedingCharInPlace(WCHAR expected, WCHAR replacement)
{
    if (_client == nullptr || replacement == 0)
    {
        return false;
    }
    const std::wstring before = _client->TextBeforeCaret(1);
    if (!before.empty())
    {
        if (before.size() != 1 || before[0] != expected)
        {
            return false;
        }
    }
    else if (!_client->CanRewriteWithoutDocumentReadback())
    {
        return false;
    }
    return _client->ReplaceTextBeforeCaret(1, std::wstring(1, replacement));
}

bool TextService::_CanInterceptSmartPunctuationConvert()
{
    const SmartPunctuationAction &state = _smartPunctuationAction;
    if (state.kind != SmartPunctuationAction::Kind::ChineseCommitted ||
        !Global::SmartPunctuationEnabled.load(std::memory_order_relaxed))
    {
        return false;
    }
    if (!Global::SmartPunctuationSpaceConvertEnabled.load(std::memory_order_relaxed))
    {
        return false;
    }
    return _IsFocusSessionCurrent(state.focusToken) && _ForegroundIdentity() == state.foregroundApp;
}

bool TextService::_CanInterceptSmartPunctuationRevert(WCHAR wch)
{
    const SmartPunctuationAction &state = _smartPunctuationAction;
    if (state.kind != SmartPunctuationAction::Kind::AsciiConverted || wch == 0 || wch != state.triggerKey ||
        !Global::SmartPunctuationEnabled.load(std::memory_order_relaxed) ||
        !Global::SmartPunctuationRepeatToChineseEnabled.load(std::memory_order_relaxed))
    {
        return false;
    }
    if (state.tick == std::chrono::steady_clock::time_point{} ||
        std::chrono::steady_clock::now() - state.tick > SMART_PUNCTUATION_REPEAT_INTERVAL)
    {
        return false;
    }
    return _IsFocusSessionCurrent(state.focusToken) && _ForegroundIdentity() == state.foregroundApp;
}

void TextService::_WriteDirectSmartPunctuationState(WCHAR triggerKey, WCHAR chinese, WCHAR ascii, WCHAR beforeChar)
{
    _smartPunctuationAction = {};
    _smartPunctuationAction.kind = SmartPunctuationAction::Kind::AsciiConverted;
    _smartPunctuationAction.triggerKey = triggerKey;
    _smartPunctuationAction.chineseLeft = chinese;
    _smartPunctuationAction.asciiLeft = ascii;
    _smartPunctuationAction.beforeChar = beforeChar;
    _smartPunctuationAction.tick = std::chrono::steady_clock::now();
    _smartPunctuationAction.focusToken = _CaptureFocusSessionToken();
    _smartPunctuationAction.foregroundApp = _ForegroundIdentity();
}

void TextService::_NoteCommittedChinesePunctuation(const std::wstring &committedText, bool autoClosedPair,
                                                   WCHAR beforeChar)
{
    if (committedText.empty() || !Global::SmartPunctuationEnabled.load(std::memory_order_relaxed))
    {
        return;
    }
    if (autoClosedPair)
    {
        return;
    }
    const WCHAR tail = committedText.back();
    if (!CompositionEngine::IsSmartPunctuationChinese(tail))
    {
        return;
    }
    _smartPunctuationAction = {};
    _smartPunctuationAction.kind = SmartPunctuationAction::Kind::ChineseCommitted;
    _smartPunctuationAction.chineseLeft = tail;
    _smartPunctuationAction.triggerKey = CompositionEngine::GetSmartPunctuationAscii(tail);
    _smartPunctuationAction.beforeChar = beforeChar;
    _smartPunctuationAction.tick = std::chrono::steady_clock::now();
    _smartPunctuationAction.focusToken = _CaptureFocusSessionToken();
    _smartPunctuationAction.foregroundApp = _ForegroundIdentity();
}

void TextService::_InvalidateSmartPunctuationShadow()
{
    _smartPunctuationShadowChar = 0;
    _smartPunctuationShadowValid = false;
}

void TextService::_UpdateSmartPunctuationShadow(UINT code, WCHAR wch, bool isEaten)
{
    switch (code)
    {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_CAPITAL:
        return;
    case VK_BACK:
    case VK_DELETE:
    case VK_INSERT:
    case VK_RETURN:
    case VK_TAB:
    case VK_ESCAPE:
    case VK_LEFT:
    case VK_RIGHT:
    case VK_UP:
    case VK_DOWN:
    case VK_HOME:
    case VK_END:
    case VK_PRIOR:
    case VK_NEXT:
        _InvalidateSmartPunctuationShadow();
        return;
    default:
        break;
    }
    if (CompositionEngine::IsSmartAsciiPunctuationKey(wch))
    {
        return;
    }
    if (isEaten || wch == 0 || std::iswprint(static_cast<wint_t>(wch)) == 0)
    {
        _InvalidateSmartPunctuationShadow();
        return;
    }
    _smartPunctuationShadowChar = wch;
    _smartPunctuationShadowValid = true;
}

void TextService::_NoteKeyForSmartPunctuation(UINT code, WCHAR wch, bool isEaten, KEYSTROKE_FUNCTION function)
{
    _UpdateSmartPunctuationShadow(code, wch, isEaten);
    // 中英文间加空格的后备记录跟着同一批按键走：每个按键（含交还宿主的）都经过这里。
    _NoteKeyForChineseAsciiSpacing(code, wch, isEaten);
    _NoteKeyForPairedPunctuation(code);
    if (function == FUNCTION_SMART_PUNCTUATION_CONVERT || function == FUNCTION_SMART_PUNCTUATION_REVERT)
    {
        return;
    }
    _ClearSmartPunctuationAction();
}

std::wstring TextService::_ResolveSmartPunctuation(WCHAR wch, WCHAR precedingChar)
{
    _ClearSmartPunctuationAction();
    const bool smartEnabled = Global::SmartPunctuationEnabled.load(std::memory_order_relaxed);
    std::wstring resolved = _engine.ResolvePunctuation(wch, precedingChar);
    if (!CompositionEngine::IsSmartAsciiPunctuationKey(wch) || !smartEnabled)
    {
        if (!resolved.empty())
        {
            _smartPunctuationShadowChar = resolved.back();
            _smartPunctuationShadowValid = true;
        }
        return resolved;
    }
    const bool committedAscii = resolved.size() == 1 && resolved[0] == wch &&
                                (Global::SmartPunctuationDirectDigitEnabled.load(std::memory_order_relaxed) ||
                                 Global::SmartPunctuationDirectLetterEnabled.load(std::memory_order_relaxed));
    if (committedAscii)
    {
        const WCHAR *chinese = _engine.GetPunctuation(wch);
        const WCHAR chineseChar = (chinese != nullptr && chinese[0] != L'\0' && chinese[1] == L'\0') ? chinese[0] : 0;
        if (chineseChar != 0)
        {
            _WriteDirectSmartPunctuationState(wch, chineseChar, wch, precedingChar);
        }
    }
    if (!resolved.empty())
    {
        _smartPunctuationShadowChar = resolved.back();
        _smartPunctuationShadowValid = true;
    }
    return resolved;
}

HRESULT TextService::_ExecuteSmartPunctuationAction(WCHAR wch, KEYSTROKE_FUNCTION function)
{
    const SmartPunctuationAction state = _smartPunctuationAction;
    _ClearSmartPunctuationAction();

    const bool smartEnabled = Global::SmartPunctuationEnabled.load(std::memory_order_relaxed);
    if (function == FUNCTION_SMART_PUNCTUATION_CONVERT)
    {
        const std::wstring plainSpace = _ApplyCharacterWidthForCommit(L" ");
        const auto insertPlainSpace = [&]() -> HRESULT { return _AddCharAndFinalize(plainSpace); };
        if (!smartEnabled || state.kind != SmartPunctuationAction::Kind::ChineseCommitted || state.chineseLeft == 0)
        {
            return insertPlainSpace();
        }
        WCHAR left = _GetPrecedingDocumentChar();
        if (left == 0)
        {
            left = state.chineseLeft;
        }
        if (left != state.chineseLeft)
        {
            return insertPlainSpace();
        }
        if (!_SmartPunctuationFingerprintMatches(state.beforeChar))
        {
            return insertPlainSpace();
        }
        if (!CompositionEngine::IsSmartPunctuationChinese(left) ||
            !Global::SmartPunctuationSpaceConvertEnabled.load(std::memory_order_relaxed))
        {
            return insertPlainSpace();
        }
        const WCHAR asciiOpen = CompositionEngine::GetSmartPunctuationAscii(left);
        if (asciiOpen == 0)
        {
            return insertPlainSpace();
        }
        // 参考实现在原地改写失败时退到 SendInput（退格 + 新字符）；macOS 上没有对应的安全做法，
        // 宿主不支持读回 / 替换时就照常插入空格（docs/porting-log.md 记为差异）。
        if (!_RewritePrecedingCharInPlace(left, asciiOpen))
        {
            return insertPlainSpace();
        }
        _smartPunctuationAction = {};
        _smartPunctuationAction.kind = SmartPunctuationAction::Kind::AsciiConverted;
        _smartPunctuationAction.triggerKey = state.triggerKey;
        _smartPunctuationAction.chineseLeft = state.chineseLeft;
        _smartPunctuationAction.asciiLeft = asciiOpen;
        _smartPunctuationAction.beforeChar = state.beforeChar;
        _smartPunctuationAction.tick = std::chrono::steady_clock::now();
        _smartPunctuationAction.focusToken = _CaptureFocusSessionToken();
        _smartPunctuationAction.foregroundApp = _ForegroundIdentity();
        _smartPunctuationShadowChar = asciiOpen;
        _smartPunctuationShadowValid = true;
        return S_OK;
    }

    const auto insertChinesePunctuation = [&]() -> HRESULT {
        std::wstring chinese;
        const WCHAR *punctuation = _engine.GetPunctuation(wch);
        if (punctuation != nullptr && punctuation[0] != L'\0')
        {
            chinese.assign(punctuation);
        }
        else if (state.chineseLeft != 0)
        {
            chinese.assign(1, state.chineseLeft);
        }
        if (chinese.empty())
        {
            return E_FAIL;
        }
        chinese = _ApplyCharacterWidthForCommit(chinese);
        const HRESULT insertHr = _AddCharAndFinalize(chinese);
        if (SUCCEEDED(insertHr))
        {
            _smartPunctuationShadowChar = chinese.back();
            _smartPunctuationShadowValid = true;
        }
        return insertHr;
    };

    if (!smartEnabled || !Global::SmartPunctuationRepeatToChineseEnabled.load(std::memory_order_relaxed) ||
        state.kind != SmartPunctuationAction::Kind::AsciiConverted || state.chineseLeft == 0)
    {
        return insertChinesePunctuation();
    }
    const WCHAR left = _GetPrecedingDocumentChar();
    if (left != 0 && left != state.asciiLeft)
    {
        return insertChinesePunctuation();
    }
    if (!_SmartPunctuationFingerprintMatches(state.beforeChar))
    {
        return insertChinesePunctuation();
    }
    if (!_RewritePrecedingCharInPlace(state.asciiLeft, state.chineseLeft))
    {
        return insertChinesePunctuation();
    }
    _smartPunctuationShadowChar = state.chineseLeft;
    _smartPunctuationShadowValid = true;
    return S_OK;
}
