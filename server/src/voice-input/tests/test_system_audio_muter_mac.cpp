// CoreAudio muter: crash-state recovery parsing and idempotent restore. The real default output
// device is only touched when MSIME_VOICE_TEST_REAL_DEVICE=1 (mute for 300 ms, then restore and
// verify the previous mute state came back).
#include "voice-input/system_audio_muter.h"

#include <CoreAudio/CoreAudio.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace
{
std::string g_data_dir;
int g_failures = 0;
void Check(bool ok, const char *label)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok)
        ++g_failures;
}
bool Exists(const std::string &path)
{
    struct stat info{};
    return stat(path.c_str(), &info) == 0;
}

bool DefaultOutputMuted(bool &muted)
{
    AudioObjectPropertyAddress address{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal,
                                       kAudioObjectPropertyElementMain};
    AudioDeviceID device = 0;
    UInt32 size = sizeof(device);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, &device) != noErr)
        return false;
    address = {kAudioDevicePropertyMute, kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain};
    if (!AudioObjectHasProperty(device, &address))
        return false;
    UInt32 value = 0;
    size = sizeof(value);
    if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &value) != noErr)
        return false;
    muted = value != 0;
    return true;
}
} // namespace

// Link-time substitute for utils/common_utils.cpp: a private data directory.
namespace CommonUtils
{
std::string get_ime_data_path()
{
    return g_data_dir;
}
} // namespace CommonUtils

int main()
{
    char pattern[] = "/tmp/msime-voice-muter-XXXXXX";
    g_data_dir = mkdtemp(pattern);
    const std::string state = g_data_dir + "/voice_system_audio_mute_state.txt";

    // A crash left a record for a device that no longer exists: restore must not fail and must
    // consume the file so later starts do not replay it.
    {
        std::ofstream out(state);
        out << "msime-test-device-that-does-not-exist\tm\t0\n";
        out << "broken line without fields\n";
        out << "msime-test-volume-device\tv\t0:0.5\t1:0.25\n";
    }
    VoiceInput::RestoreOtherSystemAudio();
    Check(!Exists(state), "crash state is consumed by restore");
    VoiceInput::RestoreOtherSystemAudio();
    Check(!Exists(state), "restore is idempotent without state");

    // A pending delayed mute is cancelled by restore before it fires.
    VoiceInput::MuteOtherSystemAudio(400);
    VoiceInput::RestoreOtherSystemAudio();
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    Check(!Exists(state), "restore cancels a delayed mute before it touches the device");

    if (const char *real = std::getenv("MSIME_VOICE_TEST_REAL_DEVICE"); real && std::string(real) == "1")
    {
        bool before = false;
        if (DefaultOutputMuted(before))
        {
            VoiceInput::MuteOtherSystemAudio(0);
            bool during = false;
            DefaultOutputMuted(during);
            Check(during, "default output device is muted while recording");
            Check(before || Exists(state), "previous state is persisted before muting");
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            VoiceInput::RestoreOtherSystemAudio();
            bool after = !before;
            DefaultOutputMuted(after);
            Check(after == before, "restore puts back the previous mute state");
            Check(!Exists(state), "restore clears the persisted state");
        }
        else
        {
            std::printf("SKIP default output device has no mute control\n");
        }
    }
    rmdir(g_data_dir.c_str());
    return g_failures == 0 ? 0 : 1;
}
