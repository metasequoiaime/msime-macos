#pragma once

// macOS side effects of the voice service, kept out of voice_input_service.cpp so the service
// translation unit stays the shared logic and tests can substitute every effect. Implementations
// live in voice_platform_mac.mm (AppKit/CoreGraphics glue) and voice_event_tap_mac.cpp.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace VoiceInput::Platform
{
// --- delivery ------------------------------------------------------------------------------
// SendInput replacement: posts one key-down/key-up pair per code point carrying the character
// as the event's Unicode string (CGEventKeyboardSetUnicodeString), tagged with
// kSyntheticEventTag. Returns the number of events posted for this character (2 = complete).
// Needs the "post events" (Accessibility) permission; without it nothing is posted and 0 is
// returned so the caller routes the text to the result card.
std::uint32_t PostUnicodeCharacter(wchar_t ch);
// Ctrl+V replacement. Saves the general pasteboard, writes `text` as its only string item.
// Returns false (pasteboard untouched) when posting is not permitted.
bool WriteTextToPasteboard(const std::wstring &text);
// Posts Command down, V down, V up, Command up (kVK_ANSI_V). Returns how many of the four events
// were posted, matching the SendInput count ClassifyCtrlVInjection expects.
std::uint32_t PostPasteShortcut();
// Releases keys of a partially posted shortcut (best effort).
void ReleasePasteShortcutKeys(bool v_key_down, bool command_key_down);
// Restores the pasteboard saved by WriteTextToPasteboard after the target had time to read it,
// unless somebody else changed the pasteboard meanwhile.
void SchedulePasteboardRestore();

// Plain copy (no restore), used by the result-card stand-in.
bool CopyTextToPasteboard(const std::wstring &text);

// --- notices ---------------------------------------------------------------------------------
// MessageBoxW replacement: a non-modal CFUserNotification; never blocks the caller.
void ShowNotice(const std::wstring &message, bool error);

// --- microphone permission (AVCaptureDevice authorization for audio) ---------------------------
enum class Permission
{
    Granted,
    Undetermined,
    Denied
};
Permission MicrophoneAccess();
// Shows the TCC prompt (needs NSMicrophoneUsageDescription in the bundle); returns immediately.
void RequestMicrophoneAccess();

// --- capture devices -------------------------------------------------------------------------
struct CaptureDeviceInfo
{
    std::string uid;
    std::string name;
    bool is_default = false;
};
std::vector<CaptureDeviceInfo> CaptureDevices();

// --- assets ----------------------------------------------------------------------------------
// <data dir>/assets/audios/<file>, else <bundle>/Contents/Resources/assets/audios/<file>, else
// next to the executable (development builds).
std::wstring ResolveCuePath(const wchar_t *filename);

// --- global key tap ---------------------------------------------------------------------------
// Optional session-level CGEventTap that mirrors the reference's global low-level keyboard hook
// (so Esc and hold releases are seen even when another input source is active). Installed only
// when the process is already trusted for Accessibility; never prompts. The handler runs on the
// main thread and returns true to swallow the event.
using KeyTapHandler = std::function<bool(int kind, std::uint16_t key_code, std::uint64_t flags, bool is_repeat)>;
bool InstallGlobalKeyTap(KeyTapHandler handler);
void RemoveGlobalKeyTap();
bool IsGlobalKeyTapInstalled();

// --- modifier poll fallback ---
// Some hosts swallow Option flagsChanged before IMK (for example kitty with
// macos_option_as_alt), so the IMK frontend never sees Right Option. Polling the HID modifier
// state sees the device-dependent Right Option bit without Accessibility permission; it only
// reports edges and is used only when the global key tap is not available.
using RightOptionPollHandler = std::function<void(bool down)>;
bool InstallRightOptionPoll(RightOptionPollHandler handler);
void RemoveRightOptionPoll();
} // namespace VoiceInput::Platform
