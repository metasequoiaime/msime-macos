#pragma once

// 参考实现 windows/src/Key/ 下与平台无关的按键策略，原样集中在这里（KeyRepeatGuard.h、CapsLockInputPolicy.h、
// CapsLockPunctuationPolicy.h、PinyinCommitShortcutPolicy.h、TemporaryJapaneseKeyPolicy.h、DeferredKeyFailurePolicy.h、
// VimMode.h 的纯函数部分、KeyFocusRecovery.h）。唯一改动：自动重复从 lParam 位 30 改成 KeyInput::repeat。

#include <Windows.h>
#include <cstddef>
#include "tip_defs.h"
#include "engine/contracts/temporary_japanese_input.h"
#include "engine/contracts/jis_kana.h"


inline bool ShouldPassCapsLockAlphabet(bool capsLockOn, bool inputInProgress, unsigned virtualKey, wchar_t character)
{
    return capsLockOn && !inputInProgress && virtualKey >= L'A' && virtualKey <= L'Z' &&
           ((character >= L'A' && character <= L'Z') || (character >= L'a' && character <= L'z'));
}


// Punctuation follows the effective input language, and Caps Lock makes letters English, so the
// mode-following paths select English punctuation while it is on. A manual punctuation toggle
// does not go through this rule: the user can still pick Chinese punctuation under Caps Lock.
inline bool FollowedPunctuationOpen(bool imeOpen, bool capsLockEnabled)
{
    return imeOpen && !capsLockEnabled;
}

// Caps Lock re-syncs punctuation only on a real edge. The key sink and the Server broadcast both
// report the same press; repeating it must not undo a manual toggle made after the first report.
inline bool ShouldResyncPunctuationForCapsLock(bool known, bool lastApplied, bool capsLockEnabled)
{
    return !known || lastApplied != capsLockEnabled;
}


// VK_RETURN, spelled out so this header stays free of <Windows.h> like the other key policies.
constexpr unsigned kVirtualKeyReturn = 0x0D;

// Shift+Enter commits the Server's converted spelling (#642). Typing uppercase ASCII with Shift
// held and pressing Enter before letting go then commits a conversion the user never asked for
// (#1102), so keybindings.commit_pinyin_shift_enter can turn the chord off. With the toggle off
// the key must fall through to the plain Enter classifier, which commits the raw input, instead
// of being eaten here.
inline bool ShouldCommitPinyinOnShiftEnter(bool enabled, unsigned virtualKey, unsigned modifiers, bool windowsKeyDown)
{
    return enabled && !windowsKeyDown && virtualKey == kVirtualKeyReturn && (modifiers & 0b00000111u) == 0b00000001u;
}


// What a failed key costs. An eaten key is never handed back to the host and
// never sent twice: whatever went wrong, the key is dropped. The reason only
// decides how much session state has to be discarded with it. Kept free of
// TSF/COM and Windows headers so the mapping is unit-tested
// (tests/deferred_key_failure_policy.cpp).

// Why an eaten key could not be applied.
enum class DeferredKeyFailureReason
{
    // Its focus token, composition epoch, reset token or focus generation was
    // replaced before it ran. Whatever replaced it owns the cleanup.
    Superseded,
    // The host refused or failed the edit session (S_FALSE from GetSelection,
    // E_NOTIMPL, TF_E_*), or the handler itself could not apply the key.
    HostEditRejected,
    // RequestEditSession failed, or the edit session could not be allocated.
    EditSessionRequestFailed,
    // The key's async request could not be posted or handed to a context.
    AsyncPostFailed,
    // Write failure, reply read failure or invalid frame, dead pipe, worker
    // disconnect, or a focus session that could not be established.
    TransportBroken,
    // The request was written but its reply never arrived: the Server may
    // already have acted on it (committed a candidate). Never resend.
    DeliveryAmbiguous,
    // The key itself was applied and both sides agree on the result, but it
    // landed in a different state than the one the keys queued behind it were
    // classified for (a language cycle answered as the binary toggle).
    ProjectionInvalidated,
};

// How much state the failure discards.
enum class DeferredKeyFailureKind
{
    // Drop the key only. No reset is started.
    Stale,
    // Offline raw lane: the TSF composition is the only authority. Drop the
    // key and the keys queued behind it; the composition stays.
    Offline,
    // Pipes are fine, but the local composition and the Server may disagree:
    // drop the key and the queue, cancel the composition locally and clear
    // the Server composition on the current focus token.
    Resync,
    // The transport is broken or its state is unknown: drop the key and the
    // queue, and run the full reset (new focus token, reply pipe reopened).
    Transport,
};

inline DeferredKeyFailureKind ResolveDeferredKeyFailure(DeferredKeyFailureReason reason, bool offlineLaneActive,
                                                        bool serverModeMayHaveChanged = false)
{
    if (reason == DeferredKeyFailureReason::ProjectionInvalidated)
    {
        // Nothing to undo on either side; only the queue behind it is wrong.
        return offlineLaneActive ? DeferredKeyFailureKind::Offline : DeferredKeyFailureKind::Resync;
    }
    // The Server changes language before answering a cycle. If that reply is
    // not applied, for any reason including a newer focus token or composition
    // epoch, clearing composition on the same token cannot restore the native
    // mode the Server already switched to (and the requester is left out of the
    // InputModeChanged broadcast): reconnect and receive a fresh snapshot. A
    // focus change is handled by the caller; activation re-sends the language.
    if (serverModeMayHaveChanged && !offlineLaneActive)
    {
        return DeferredKeyFailureKind::Transport;
    }
    switch (reason)
    {
    case DeferredKeyFailureReason::Superseded:
        return DeferredKeyFailureKind::Stale;
    case DeferredKeyFailureReason::TransportBroken:
    case DeferredKeyFailureReason::DeliveryAmbiguous:
        return DeferredKeyFailureKind::Transport;
    case DeferredKeyFailureReason::HostEditRejected:
    case DeferredKeyFailureReason::EditSessionRequestFailed:
    case DeferredKeyFailureReason::AsyncPostFailed:
    default:
        return offlineLaneActive ? DeferredKeyFailureKind::Offline : DeferredKeyFailureKind::Resync;
    }
}

// Reason for an edit session that ran but did not apply its key. The caller
// derives the flags from the session's own validation and HRESULT.
inline DeferredKeyFailureReason ClassifyEditSessionFailure(bool superseded, bool deliveryAmbiguous,
                                                           bool transportBroken, bool projectionInvalidated = false)
{
    if (superseded)
    {
        return DeferredKeyFailureReason::Superseded;
    }
    if (deliveryAmbiguous)
    {
        return DeferredKeyFailureReason::DeliveryAmbiguous;
    }
    if (transportBroken)
    {
        return DeferredKeyFailureReason::TransportBroken;
    }
    if (projectionInvalidated)
    {
        return DeferredKeyFailureReason::ProjectionInvalidated;
    }
    return DeferredKeyFailureReason::HostEditRejected;
}

// Server candidate keys whose reply is an acknowledgement only: they page or
// move the highlight and can never commit text (the Server commits only for
// selection keys, Ctrl+Enter, word-to-character -/= and the punctuation it
// lists by character). A reply missing past the ordinary wait is then a soft
// miss, not a lost commit: no teardown, no queue clear.
// The values are the Win32 virtual-key codes.
inline bool IsCandidateNavigationOnlyKey(unsigned int virtualKey)
{
    constexpr unsigned int kTab = 0x09;      // VK_TAB; Shift+Tab pages back
    constexpr unsigned int kPageUp = 0x21;   // VK_PRIOR
    constexpr unsigned int kPageDown = 0x22; // VK_NEXT
    constexpr unsigned int kUp = 0x26;       // VK_UP
    constexpr unsigned int kDown = 0x28;     // VK_DOWN
    return virtualKey == kTab || virtualKey == kPageUp || virtualKey == kPageDown || virtualKey == kUp ||
           virtualKey == kDown;
}


// fForeground means this TIP became the thread's keystroke handler, which TSF
// also reports right after AdviseKeyEventSink in a process started in the
// background. Only a thread that holds input focus may start a session.
inline bool ShouldRecoverNamedpipeOnKeyFocus(bool foreground, bool threadFocused, bool connected, bool focusStateOwner)
{
    return foreground && threadFocused && !connected && focusStateOwner;
}

// KeyRepeatGuard.h：Backspace 按住不放时，组合在这次按住期间结束之后的自动重复不能交还宿主（#347）。
inline bool ShouldSuppressBackspaceRepeat(bool armed, bool compositionActive, bool repeat)
{
    return armed && repeat && !compositionActive;
}

inline bool IsFreshCapsLockKeyDown(UINT key, bool repeat)
{
    return key == VK_CAPITAL && !repeat;
}

// TemporaryJapaneseKeyPolicy.h
inline _KEYSTROKE_STATE ClassifyJapaneseKey(UINT key, WCHAR character, UINT modifiers, bool japanese,
                                            FanyImeTemporaryJapanese::Policy policy, const WCHAR *raw,
                                            std::size_t length, bool composition_active)
{
    using namespace FanyImeTemporaryJapanese;
    switch (ClassifyKey(key, character, modifiers, japanese, policy, raw, length, composition_active))
    {
    case KeyAction::LongVowel:
        return {CATEGORY_COMPOSING, FUNCTION_INPUT};
    case KeyAction::Punctuation:
        return {CATEGORY_COMPOSING, FUNCTION_PUNCTUATION};
    default:
        return {CATEGORY_NONE, FUNCTION_NONE};
    }
}

// JisKanaKey.h。macOS：参考实现从 lParam 取 Set 1 扫描码（为 0 时用 MapVirtualKeyW 按虚拟键反查）；这里的
// scan 是入口按物理键码换出的同一位置扫描码（KeyInput::scanCode），没有扫描码的键（小键盘、合成的按键）
// 不当假名键。
inline bool ClassifyJisKana(UINT vk, unsigned scan, UINT mods, bool japaneseMode,
                            FanyImeTemporaryJapanese::Policy policy, const wchar_t *raw, size_t length, WCHAR &ch)
{
    using namespace FanyImeTemporaryJapanese;
    if (!(policy & JisKana) || (policy & EnglishCandidates) || (mods & 6u) ||
        !IsMode(japaneseMode, policy, raw, length))
        return false;
    if (japaneseMode && !length && (policy & Allowed) && vk == 'R' && (mods & 1u))
        return false;
    if (japanese::JisEditKey(vk) || vk == VK_RETURN)
        return !(mods & 7u) && length > (japaneseMode ? 0u : 1u);
    if (vk == VK_PACKET || (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) || scan == 0)
        return false;
    const auto kana = japanese::JisKanaKey(scan, (mods & 1u) != 0);
    if (!kana)
        return false;
    ch = kana;
    return true;
}

// VimMode.h：英文模式之外，Esc 在没有组合时把输入法切到英文（只对 input.vim_mode_apps 列出的宿主）。
namespace VimMode
{
constexpr bool ShouldSwitchToEnglish(unsigned key, bool eaten, bool repeat, unsigned modifiers, bool winDown,
                                     bool compositionActive, bool deferredKeysPending)
{
    return key == 0x1B && !eaten && !repeat && modifiers == 0 && !winDown && !compositionActive && !deferredKeysPending;
}
} // namespace VimMode
