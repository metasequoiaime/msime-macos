#pragma once

#include <cstdint>

namespace VoiceInput
{
// Lifecycle. Initialize/Shutdown/RefreshKeyboardHook run on the AppKit main thread (the
// reference's Server UI thread).
bool Initialize();
// Re-reads the hotkey configuration. On macOS this (re)installs the optional global CGEventTap
// when Accessibility is granted; see HandleKeyDown below.
void RefreshKeyboardHook();
void SetImeActive(bool active);
void Shutdown();
void ToggleRecording();
// External platform controllers enqueue lifecycle commands on the same
// serialized voice-control thread as tray and hotkey input.
void StartRecording();
void StopRecording();
void CancelRecording();
bool IsRecording();
// VoiceInsertReceipt (reference #1625): report whether each InsertVoiceText
// chunk reached the host document, so a failure keeps the transcript on the card.
void RecordTsfInsertReceipt(std::uint64_t client, std::uint64_t receipt, bool accepted);
void AbandonTsfInsertReceipts(std::uint64_t client);

// ---------------------------------------------------------------------------------------------
// macOS additions (the Windows build had a global WH_KEYBOARD_LL hook and WinEvent/UIA focus
// tracking; an IMK input method only sees keys while it is the active input source).
// ---------------------------------------------------------------------------------------------

// The IMK controller reports the text client that owns keyboard focus: call it from
// activateServer: with the client's id (the same id the in-process pipe layer reports through
// GetActivePipeClient().client_id, so TSF-mode delivery can bind the route) and the client's pid
// (0 when unknown), and with (0, 0) from deactivateServer:. Every change advances the focus
// generation, so a result recognized after focus moved goes to the result card instead of the
// new field. Thread-safe.
void SetFocusedClient(std::uint64_t client_id, std::int32_t process_id);

// Key gesture entry for IMK handleEvent:client:, main thread. Arguments are the raw NSEvent
// values: keyCode (kVK_*) and modifierFlags (including the device-dependent NX_DEVICE* bits).
// Returns true when the event was consumed by voice input and must not reach the client / the
// composition logic. The gestures mirror the reference hook: Right Option hold (≈ RAlt),
// Control+Command hold (≈ Ctrl+Win), Right Control+Right Option hold (≈ RCtrl+RAlt), Space
// while holding locks, Control+F9 toggles, Esc cancels a recording.
//
// recognizedEvents: must include NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged
// so releases are seen. When the optional global event tap is installed (Accessibility granted;
// see IsGlobalKeyTapActive) these functions return false without touching the state machine:
// the tap already saw the same event first.
bool HandleFlagsChanged(std::uint16_t key_code, std::uint64_t modifier_flags);
bool HandleKeyDown(std::uint16_t key_code, std::uint64_t modifier_flags, bool is_repeat);
bool HandleKeyUp(std::uint16_t key_code, std::uint64_t modifier_flags);
bool IsGlobalKeyTapActive();

// Keyboard events the voice service posts itself (SendInput/Ctrl+V delivery) carry this value in
// kCGEventSourceUserData. The IMK controller must let such events pass untouched
// (CGEventGetIntegerValueField(event.CGEvent, kCGEventSourceUserData) == kSyntheticEventTag),
// otherwise the posted characters would be fed into the composition engine.
inline constexpr std::int64_t kSyntheticEventTag = 0x4D53494D45564F49; // "MSIMEVOI"
} // namespace VoiceInput
