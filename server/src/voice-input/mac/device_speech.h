#pragma once

#include <functional>
#include <string>
#include <vector>

namespace VoiceInput::Platform
{
// Called only after the user chooses device recognition and starts dictation.
bool PrepareDeviceSpeech(const std::string &language);
std::string TranscribeOnDevice(const std::vector<float> &samples, unsigned sampleRate,
                               const std::string &language, const std::function<bool()> &cancelled,
                               std::string &error);
}
