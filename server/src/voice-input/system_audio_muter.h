#pragma once

namespace VoiceInput
{
// Windows muted every other process's audio session on the default render endpoint. macOS has
// no public per-process session volume, so this mutes the default output device itself
// (kAudioDevicePropertyMute, or volume 0 on devices without a mute control) and our own cue
// sounds are silenced too. delay_ms lets the start cue finish first; Restore cancels a pending
// mute. The previous state is persisted under the data directory before the device is touched,
// so Restore (called at Initialize) also undoes a mute left by a crash. Restore is idempotent.
void MuteOtherSystemAudio(unsigned delay_ms = 0);
void RestoreOtherSystemAudio();
} // namespace VoiceInput
