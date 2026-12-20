#include "system_audio_muter.h"
#include "utils/common_utils.h"

#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// macOS port of the WASAPI session muter. One saved record per muted device:
//   <device uid>\t<m|v>\t<previous mute 0/1 or previous volume scalar per channel...>
namespace
{
struct SavedDevice
{
    std::string uid;
    bool used_mute = true;
    std::uint32_t was_muted = 0;
    // Element 0 (main) first, then channels 1..n; used only when the device has no mute control.
    std::vector<std::pair<AudioObjectPropertyElement, Float32>> volumes;
};

std::mutex g_mutex;
std::condition_variable g_cv;
bool g_active = false;
std::uint64_t g_generation = 0;
std::vector<SavedDevice> g_saved;
std::thread g_delay_thread;

std::string StateFilePath()
{
    return CommonUtils::get_ime_data_path() + "/voice_system_audio_mute_state.txt";
}

AudioObjectPropertyAddress Address(AudioObjectPropertySelector selector,
                                   AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal,
                                   AudioObjectPropertyElement element = kAudioObjectPropertyElementMain)
{
    return AudioObjectPropertyAddress{selector, scope, element};
}

AudioDeviceID DefaultOutputDevice()
{
    AudioDeviceID device = kAudioObjectUnknown;
    UInt32 size = sizeof(device);
    const auto address = Address(kAudioHardwarePropertyDefaultOutputDevice);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, &device) != noErr)
        return kAudioObjectUnknown;
    return device;
}

std::string DeviceUid(AudioDeviceID device)
{
    CFStringRef uid = nullptr;
    UInt32 size = sizeof(uid);
    const auto address = Address(kAudioDevicePropertyDeviceUID);
    if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &uid) != noErr || !uid)
        return {};
    char buffer[512]{};
    const bool ok = CFStringGetCString(uid, buffer, sizeof(buffer), kCFStringEncodingUTF8);
    CFRelease(uid);
    return ok ? std::string(buffer) : std::string();
}

AudioDeviceID DeviceForUid(const std::string &uid)
{
    CFStringRef cf_uid = CFStringCreateWithCString(nullptr, uid.c_str(), kCFStringEncodingUTF8);
    if (!cf_uid)
        return kAudioObjectUnknown;
    AudioDeviceID device = kAudioObjectUnknown;
    UInt32 size = sizeof(device);
    const auto address = Address(kAudioHardwarePropertyTranslateUIDToDevice);
    const OSStatus status = AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, sizeof(cf_uid), &cf_uid,
                                                       &size, &device);
    CFRelease(cf_uid);
    return status == noErr ? device : kAudioObjectUnknown;
}

bool Settable(AudioDeviceID device, const AudioObjectPropertyAddress &address)
{
    Boolean settable = false;
    return AudioObjectHasProperty(device, &address) &&
           AudioObjectIsPropertySettable(device, &address, &settable) == noErr && settable;
}

bool SetMute(AudioDeviceID device, std::uint32_t muted)
{
    const auto address = Address(kAudioDevicePropertyMute, kAudioDevicePropertyScopeOutput);
    UInt32 value = muted;
    return AudioObjectSetPropertyData(device, &address, 0, nullptr, sizeof(value), &value) == noErr;
}

bool SetVolume(AudioDeviceID device, AudioObjectPropertyElement element, Float32 value)
{
    const auto address =
        Address(kAudioDevicePropertyVolumeScalar, kAudioDevicePropertyScopeOutput, element);
    return AudioObjectSetPropertyData(device, &address, 0, nullptr, sizeof(value), &value) == noErr;
}

void PersistLocked()
{
    std::ofstream output(StateFilePath(), std::ios::binary | std::ios::trunc);
    if (!output)
        return;
    for (const SavedDevice &saved : g_saved)
    {
        output << saved.uid << '\t' << (saved.used_mute ? 'm' : 'v');
        if (saved.used_mute)
            output << '\t' << saved.was_muted;
        for (const auto &[element, volume] : saved.volumes)
            output << '\t' << element << ':' << volume;
        output << '\n';
    }
}

void ClearStateFile()
{
    std::remove(StateFilePath().c_str());
}

void RestoreDevice(const SavedDevice &saved)
{
    const AudioDeviceID device = DeviceForUid(saved.uid);
    if (device == kAudioObjectUnknown)
        return;
    if (saved.used_mute)
    {
        SetMute(device, saved.was_muted);
        return;
    }
    for (const auto &[element, volume] : saved.volumes)
        SetVolume(device, element, volume);
}

// Reads the device state and records it before changing anything.
void MuteDefaultDeviceLocked()
{
    const AudioDeviceID device = DefaultOutputDevice();
    if (device == kAudioObjectUnknown)
        return;
    SavedDevice saved;
    saved.uid = DeviceUid(device);
    if (saved.uid.empty())
        return;
    const auto mute_address = Address(kAudioDevicePropertyMute, kAudioDevicePropertyScopeOutput);
    if (Settable(device, mute_address))
    {
        UInt32 muted = 0;
        UInt32 size = sizeof(muted);
        if (AudioObjectGetPropertyData(device, &mute_address, 0, nullptr, &size, &muted) != noErr)
            return;
        if (muted != 0)
            return; // Already silent; nothing to restore later.
        saved.used_mute = true;
        saved.was_muted = 0;
        g_saved.push_back(saved);
        PersistLocked();
        if (!SetMute(device, 1))
        {
            g_saved.pop_back();
            PersistLocked();
        }
        return;
    }
    // No mute control: zero the main and per-channel volume scalars that are settable.
    saved.used_mute = false;
    for (AudioObjectPropertyElement element = 0; element <= 8; ++element)
    {
        const auto address = Address(kAudioDevicePropertyVolumeScalar, kAudioDevicePropertyScopeOutput, element);
        if (!Settable(device, address))
            continue;
        Float32 volume = 0;
        UInt32 size = sizeof(volume);
        if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &volume) == noErr)
            saved.volumes.emplace_back(element, volume);
    }
    if (saved.volumes.empty())
        return;
    g_saved.push_back(saved);
    PersistLocked();
    for (const auto &entry : saved.volumes)
        SetVolume(device, entry.first, 0.0f);
}

void RestoreFromDisk()
{
    std::ifstream input(StateFilePath(), std::ios::binary);
    if (!input)
        return;
    std::vector<SavedDevice> recorded;
    std::string line;
    while (std::getline(input, line))
    {
        std::vector<std::string> fields;
        std::size_t start = 0;
        for (;;)
        {
            const std::size_t tab = line.find('\t', start);
            fields.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
            if (tab == std::string::npos)
                break;
            start = tab + 1;
        }
        if (fields.size() < 2 || fields[0].empty())
            continue;
        SavedDevice saved;
        saved.uid = fields[0];
        saved.used_mute = fields[1] == "m";
        std::size_t index = 2;
        if (saved.used_mute)
        {
            if (fields.size() < 3)
                continue;
            saved.was_muted = fields[2] == "1" ? 1 : 0;
            index = 3;
        }
        for (; index < fields.size(); ++index)
        {
            const std::size_t colon = fields[index].find(':');
            if (colon == std::string::npos)
                continue;
            try
            {
                saved.volumes.emplace_back(static_cast<AudioObjectPropertyElement>(std::stoul(fields[index].substr(0, colon))),
                                           std::stof(fields[index].substr(colon + 1)));
            }
            catch (...)
            {
            }
        }
        recorded.push_back(std::move(saved));
    }
    input.close();
    for (const SavedDevice &saved : recorded)
        RestoreDevice(saved);
    ClearStateFile();
}
} // namespace

void VoiceInput::MuteOtherSystemAudio(unsigned delay_ms)
{
    RestoreOtherSystemAudio();
    std::uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_active = true;
        generation = ++g_generation;
        if (delay_ms == 0)
        {
            MuteDefaultDeviceLocked();
            return;
        }
    }
    // Wait for the start cue without holding up the control thread. Restore bumps the generation
    // and wakes this waiter, so a short recording never mutes after it already ended.
    try
    {
        g_delay_thread = std::thread([generation, delay_ms] {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_cv.wait_for(lock, std::chrono::milliseconds(delay_ms), [generation] { return g_generation != generation; });
            if (g_active && g_generation == generation)
                MuteDefaultDeviceLocked();
        });
    }
    catch (...)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_active = false;
    }
}

void VoiceInput::RestoreOtherSystemAudio()
{
    std::thread pending;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        ++g_generation;
        g_active = false;
        for (const SavedDevice &saved : g_saved)
            RestoreDevice(saved);
        g_saved.clear();
        pending = std::move(g_delay_thread);
    }
    g_cv.notify_all();
    if (pending.joinable())
        pending.join();
    // Anything still on disk was left by a previous process.
    std::lock_guard<std::mutex> lock(g_mutex);
    RestoreFromDisk();
}
