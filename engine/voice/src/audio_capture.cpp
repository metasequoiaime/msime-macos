#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "audio_capture.h"
#include <atomic>
#include <cstring>
#include <string>
#include <utility>
#if defined(__APPLE__)
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#endif
namespace metasequoia::voice
{
struct AudioCapture::Impl
{
    ma_device device{};
    ma_context context{};
    ma_device_id selected_id{};
    bool context_initialized = false;
    bool use_selected_id = false;
    bool initialized = false;
    bool running = false;
    std::string configured_uid;
#if defined(__APPLE__)
    std::string configured_default_uid;
#endif
    AudioCallback callback;
    std::atomic_bool failed{false};
    static void receive(ma_device *device, void *, const void *input, ma_uint32 frames) noexcept
    {
        auto *self = static_cast<Impl *>(device->pUserData);
        if (!input || self->failed.load())
            return;
        try
        {
            if (self->callback)
                self->callback(static_cast<const float *>(input), frames);
        }
        catch (...)
        {
            self->failed = true;
        }
    }
};
namespace
{
#if defined(__APPLE__)
std::string CurrentDefaultInputDeviceUid()
{
    AudioDeviceID device = kAudioObjectUnknown;
    UInt32 device_size = sizeof(device);
    AudioObjectPropertyAddress default_address{kAudioHardwarePropertyDefaultInputDevice,
                                               kAudioObjectPropertyScopeGlobal,
                                               kAudioObjectPropertyElementMain};
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &default_address, 0, nullptr, &device_size, &device) !=
            noErr ||
        device == kAudioObjectUnknown)
        return {};
    CFStringRef uid = nullptr;
    UInt32 uid_size = sizeof(uid);
    AudioObjectPropertyAddress uid_address{kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal,
                                           kAudioObjectPropertyElementMain};
    if (AudioObjectGetPropertyData(device, &uid_address, 0, nullptr, &uid_size, &uid) != noErr || !uid)
        return {};
    char buffer[512]{};
    const bool ok = CFStringGetCString(uid, buffer, sizeof(buffer), kCFStringEncodingUTF8);
    CFRelease(uid);
    return ok ? std::string(buffer) : std::string();
}
#endif

} // namespace

void AudioCapture::shutdown_device()
{
    Impl &impl = *impl_;
    if (impl.running)
    {
        ma_device_stop(&impl.device);
        impl.running = false;
    }
    if (impl.initialized)
    {
        ma_device_uninit(&impl.device);
        impl.initialized = false;
    }
    if (impl.context_initialized)
    {
        ma_context_uninit(&impl.context);
        impl.context_initialized = false;
    }
    impl.use_selected_id = false;
    impl.configured_uid.clear();
#if defined(__APPLE__)
    impl.configured_default_uid.clear();
#endif
    impl.callback = {};
}

AudioCapture::AudioCapture() : impl_(std::make_unique<Impl>())
{
}
AudioCapture::~AudioCapture()
{
    shutdown_device();
}
bool AudioCapture::start(AudioCallback callback)
{
    return start(std::move(callback), std::string());
}

bool AudioCapture::start(AudioCallback callback, const std::string &device_uid)
{
    if (!callback)
        return false;
    if (impl_->running)
    {
        ma_device_stop(&impl_->device);
        impl_->running = false;
        impl_->failed = false;
    }
    bool reuse = impl_->initialized && impl_->configured_uid == device_uid;
#if defined(__APPLE__)
    const std::string default_uid = device_uid.empty() ? CurrentDefaultInputDeviceUid() : std::string();
    if (reuse && device_uid.empty())
        reuse = impl_->configured_default_uid == default_uid;
#endif
    if (reuse)
    {
        // Keep `callback` intact until we know the cached device started; a
        // failed start falls through to a full rebuild with the same callback.
        impl_->callback = callback;
        impl_->failed = false;
        if (ma_device_start(&impl_->device) == MA_SUCCESS)
        {
            impl_->running = true;
            return true;
        }
        // The cached device was lost or its format changed; rebuild it once.
        shutdown_device();
    }
    else if (impl_->initialized || impl_->context_initialized)
    {
        shutdown_device();
    }

    impl_->callback = std::move(callback);
    impl_->failed = false;
    impl_->use_selected_id = false;
    auto config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_f32;
    config.capture.channels = 1;
    config.sampleRate = 16000;
    config.dataCallback = Impl::receive;
    config.pUserData = impl_.get();
    if (!device_uid.empty())
    {
        if (ma_context_init(nullptr, 0, nullptr, &impl_->context) != MA_SUCCESS)
        {
            impl_->callback = {};
            return false;
        }
        impl_->context_initialized = true;
        ma_device_info *capture_infos = nullptr;
        ma_uint32 capture_count = 0;
        if (ma_context_get_devices(&impl_->context, nullptr, nullptr, &capture_infos, &capture_count) != MA_SUCCESS)
        {
            shutdown_device();
            return false;
        }
        for (ma_uint32 i = 0; i < capture_count; ++i)
        {
            if (std::strcmp(capture_infos[i].id.coreaudio, device_uid.c_str()) == 0)
            {
                impl_->selected_id = capture_infos[i].id;
                impl_->use_selected_id = true;
                config.capture.pDeviceID = &impl_->selected_id;
                break;
            }
        }
        if (!impl_->use_selected_id)
        {
            shutdown_device();
            return false;
        }
    }
    ma_context *context = impl_->use_selected_id ? &impl_->context : nullptr;
    if (ma_device_init(context, &config, &impl_->device) != MA_SUCCESS)
    {
        shutdown_device();
        return false;
    }
    impl_->initialized = true;
    impl_->configured_uid = device_uid;
#if defined(__APPLE__)
    impl_->configured_default_uid = device_uid.empty() ? default_uid : std::string();
#endif
    if (ma_device_start(&impl_->device) != MA_SUCCESS)
    {
        shutdown_device();
        return false;
    }
    impl_->running = true;
    return true;
}
void AudioCapture::stop()
{
    if (impl_->running)
    {
        ma_device_stop(&impl_->device);
        impl_->running = false;
    }
    impl_->callback = {};
}
bool AudioCapture::callback_failed() const
{
    return impl_->failed.load();
}
} // namespace metasequoia::voice
