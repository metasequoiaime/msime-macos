#pragma once

#include <cstdint>

namespace VoiceInput::Detail
{
// The gesture state machine that the Windows low-level keyboard hook ran, fed with Windows
// virtual-key codes (VK_RMENU, VK_LCONTROL, VK_RCONTROL, VK_LWIN, VK_RWIN, VK_F9, VK_SPACE,
// VK_ESCAPE; values from winshim). Returns true when the key is consumed. The macOS entry points
// (HandleFlagsChanged/HandleKeyDown/HandleKeyUp and the optional event tap) translate kVK_* codes
// with TranslateMacKey and call this; tests feed it synthetic events directly.
bool HandleGestureKey(std::uint32_t vk, bool down);

// Maps a macOS key event to the VK the state machine understands. For flagsChanged events
// `down` comes from the device-dependent modifier bit of that very key. Returns false for keys
// the voice gestures do not track.
enum class MacKeyEventKind
{
    FlagsChanged,
    KeyDown,
    KeyUp
};
bool TranslateMacKey(MacKeyEventKind kind, std::uint16_t key_code, std::uint64_t modifier_flags, std::uint32_t &vk,
                     bool &down);
} // namespace VoiceInput::Detail
