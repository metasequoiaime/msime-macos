#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "audio_capture.h"
#include <atomic>
#include <cstring>
#include <string>
#include <utility>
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
AudioCapture::AudioCapture() : impl_(std::make_unique<Impl>())
{
}
AudioCapture::~AudioCapture()
{
    stop();
}
bool AudioCapture::start(AudioCallback callback)
{
    return start(std::move(callback), std::string());
}

bool AudioCapture::start(AudioCallback callback, const std::string &device_uid)
{
    stop();
    if (!callback)
        return false;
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
            stop();
            impl_->callback = {};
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
            stop();
            impl_->callback = {};
            return false;
        }
    }
    ma_context *context = impl_->use_selected_id ? &impl_->context : nullptr;
    if (ma_device_init(context, &config, &impl_->device) != MA_SUCCESS)
    {
        stop();
        impl_->callback = {};
        return false;
    }
    impl_->initialized = true;
    if (ma_device_start(&impl_->device) != MA_SUCCESS)
    {
        stop();
        return false;
    }
    return true;
}
void AudioCapture::stop()
{
    if (impl_->initialized)
    {
        ma_device_uninit(&impl_->device);
        impl_->initialized = false;
    }
    if (impl_->context_initialized)
    {
        ma_context_uninit(&impl_->context);
        impl_->context_initialized = false;
    }
    impl_->use_selected_id = false;
    impl_->callback = {};
}
bool AudioCapture::callback_failed() const
{
    return impl_->failed.load();
}
} // namespace metasequoia::voice
