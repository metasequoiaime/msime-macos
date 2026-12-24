#pragma once

// Cue playback stays in the platform host. Its miniaudio declarations and implementation come
// from the engine's VoiceCapture dependency (CoreAudio backend on macOS; mp3 via dr_mp3).

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

struct ma_engine;
struct ma_sound;

class CuePlayer
{
  public:
    CuePlayer();
    ~CuePlayer();

    // open_now=false 只记下路径，音频设备推迟到第一次播放时才打开：miniaudio 引擎一打开就占着
    // WASAPI 播放设备和一条常驻音频线程，没开语音输入的用户不该为它付内存和唤醒。
    bool init(const std::wstring &start_path, const std::wstring &end_path, bool open_now = true);
    void shutdown();

    void play_start();
    void play_end();
    double start_duration_ms();

  private:
    // 引擎只要在运行，coreaudiod 就替本进程持有 PreventUserIdleSystemSleep，机器不会自动睡眠。播完并空闲几秒后
    // 停掉输出设备（引擎和已解码的提示音保留），下一次播放再启动。延迟任务可能晚于 CuePlayer 析构，状态单独共享。
    struct IdleStop
    {
        std::recursive_mutex mutex;
        ma_engine *engine = nullptr; // 引擎关闭后为空
        std::uint64_t generation = 0;
    };

    void schedule_idle_stop();
    bool open();
    bool load_sound(const std::wstring &path, ma_sound *sound, bool *loaded_flag, const char *label);
    bool play_sound(ma_sound *sound, bool loaded_flag, const char *label);
    std::string wstring_to_utf8(const std::wstring &wstr) const;

    std::shared_ptr<IdleStop> idle_ = std::make_shared<IdleStop>();
    ma_engine *engine_ = nullptr;
    ma_sound *start_sound_ = nullptr;
    ma_sound *end_sound_ = nullptr;
    std::wstring start_path_;
    std::wstring end_path_;
    // init 之后、shutdown 之前为 true；打开失败也会清掉，和原先一样之后的播放都静默跳过，不反复重试。
    bool configured_ = false;
    bool engine_initialized_ = false;
    bool start_loaded_ = false;
    bool end_loaded_ = false;
};
