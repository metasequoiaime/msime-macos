#include "cue_player.h"
#include "miniaudio.h"
#include "string_convert.h"

#include <dispatch/dispatch.h>

#include <cstdio>

CuePlayer::CuePlayer()
{
    engine_ = new ma_engine();
    start_sound_ = new ma_sound();
    end_sound_ = new ma_sound();
}

CuePlayer::~CuePlayer()
{
    shutdown();
    delete end_sound_;
    delete start_sound_;
    delete engine_;
    end_sound_ = nullptr;
    start_sound_ = nullptr;
    engine_ = nullptr;
}

bool CuePlayer::init(const std::wstring &start_path, const std::wstring &end_path, bool open_now)
{
    std::lock_guard lock(idle_->mutex);
    shutdown();
    start_path_ = start_path;
    end_path_ = end_path;
    configured_ = true;
    return !open_now || open();
}

bool CuePlayer::open()
{
    std::lock_guard lock(idle_->mutex);
    if (engine_initialized_)
    {
        return true;
    }
    if (!configured_)
    {
        return false;
    }

    ma_engine_config config = ma_engine_config_init();
    config.noAutoStart = MA_TRUE;
    if (ma_engine_init(&config, engine_) != MA_SUCCESS)
    {
        printf("[AUDIO] CuePlayer engine init failed.\n");
        fflush(stdout);
        configured_ = false;
        return false;
    }
    engine_initialized_ = true;
    idle_->engine = engine_;

    load_sound(start_path_, start_sound_, &start_loaded_, "start");
    load_sound(end_path_, end_sound_, &end_loaded_, "end");

    return true;
}

void CuePlayer::shutdown()
{
    std::lock_guard lock(idle_->mutex);
    if (start_loaded_)
    {
        ma_sound_uninit(start_sound_);
        start_loaded_ = false;
    }

    if (end_loaded_)
    {
        ma_sound_uninit(end_sound_);
        end_loaded_ = false;
    }

    ++idle_->generation;
    idle_->engine = nullptr;
    if (engine_initialized_)
    {
        ma_engine_uninit(engine_);
        engine_initialized_ = false;
    }
    configured_ = false;
}

void CuePlayer::play_start()
{
    std::lock_guard lock(idle_->mutex);
    open();
    play_sound(start_sound_, start_loaded_, "start");
}

void CuePlayer::play_end()
{
    std::lock_guard lock(idle_->mutex);
    open();
    play_sound(end_sound_, end_loaded_, "end");
}

double CuePlayer::start_duration_ms()
{
    std::lock_guard lock(idle_->mutex);
    if (!start_loaded_ || !engine_initialized_)
        return 0.0;
    float seconds = 0.0f;
    if (ma_sound_get_length_in_seconds(start_sound_, &seconds) != MA_SUCCESS || seconds <= 0.0f)
        return 0.0;
    return static_cast<double>(seconds) * 1000.0;
}

bool CuePlayer::load_sound(const std::wstring &path, ma_sound *sound, bool *loaded_flag, const char *label)
{
    *loaded_flag = false;

    if (!engine_initialized_ || path.empty())
    {
        return false;
    }

    const std::string utf8_path = wstring_to_utf8(path);
    if (utf8_path.empty())
    {
        printf("[AUDIO] Failed to convert %s cue path.\n", label);
        fflush(stdout);
        return false;
    }

    if (ma_sound_init_from_file(engine_, utf8_path.c_str(), 0, nullptr, nullptr, sound) != MA_SUCCESS)
    {
        printf("[AUDIO] Failed to load %s cue: %ls\n", label, path.c_str());
        fflush(stdout);
        return false;
    }

    *loaded_flag = true;
    return true;
}

bool CuePlayer::play_sound(ma_sound *sound, bool loaded_flag, const char *label)
{
    if (!engine_initialized_ || !loaded_flag)
    {
        return false;
    }

    ma_sound_stop(sound);
    if (ma_sound_seek_to_pcm_frame(sound, 0) != MA_SUCCESS)
    {
        printf("[AUDIO] Failed to seek %s cue.\n", label);
        fflush(stdout);
        return false;
    }

    if (ma_engine_start(engine_) != MA_SUCCESS || ma_sound_start(sound) != MA_SUCCESS)
    {
        printf("[AUDIO] Failed to play %s cue.\n", label);
        fflush(stdout);
        schedule_idle_stop();
        return false;
    }

    schedule_idle_stop();
    return true;
}

void CuePlayer::schedule_idle_stop()
{
    struct Request
    {
        std::weak_ptr<IdleStop> idle;
        std::uint64_t generation;
    };
    constexpr std::int64_t kIdleDelay = 5 * static_cast<std::int64_t>(NSEC_PER_SEC);
    auto *request = new Request{idle_, ++idle_->generation};
    dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, kIdleDelay), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0),
                     request, [](void *context) {
                         const std::unique_ptr<Request> request(static_cast<Request *>(context));
                         const auto idle = request->idle.lock();
                         if (!idle)
                             return;
                         std::lock_guard lock(idle->mutex);
                         // 期间又播放过或已关闭：由更新的那次任务负责。
                         if (idle->engine && idle->generation == request->generation)
                             ma_engine_stop(idle->engine);
                     });
}

std::string CuePlayer::wstring_to_utf8(const std::wstring &wstr) const
{
    // macOS: std::wstring is UTF-32; the shared converter replaces invalid code points.
    return msime::text::WideToUtf8(wstr);
}
