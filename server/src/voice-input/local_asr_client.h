#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// macOS：通过独立 helper 进程 msime-voice-local 做本地 sherpa-onnx 识别（对应 ../msime 的
// LocalVoiceRequest）。协议是 stdin/stdout JSON-lines：start/audio/finish/cancel。
class LocalAsrClient
{
  public:
    using TranscriptCallback = std::function<void(const std::string &)>;

    LocalAsrClient(std::string model_path, std::string language, TranscriptCallback transcript_callback = {});
    ~LocalAsrClient();
    LocalAsrClient(const LocalAsrClient &) = delete;
    LocalAsrClient &operator=(const LocalAsrClient &) = delete;

    static bool ModelDirectoryInstalled(const std::string &path);
    static std::string HelperPath();

    bool Start();
    // Split startup so the caller can begin capture/UI feedback while a fresh
    // helper loads the model. Launch spawns/reuses the helper and queues start.
    bool Launch();
    bool WaitStarted();
    void SetTranscriptCallback(TranscriptCallback transcript_callback);
    bool IsReusable() const;
    // After Cancel(), wait until the helper acknowledges the cancellation and
    // return the process to the idle state so the next session can reuse it
    // without reloading the model.
    bool PrepareIdle(std::chrono::milliseconds timeout = std::chrono::milliseconds(800));
    void PushFloatSamples(const float *samples, std::size_t count);
    std::string Finish();
    std::string LastError() const;
    void Cancel();

  private:
    void ReaderLoop();
    void WriterLoop();
    bool EnqueueLine(std::string line);
    bool WriteAll(const std::string &line);
    void Fail(const std::string &error);
    void StopProcess();

    std::string model_path_;
    std::string language_;
    TranscriptCallback transcript_callback_;
    std::uint64_t session_id_ = 1;
    int stdin_fd_ = -1;
    int stdout_fd_ = -1;
    long long pid_ = -1;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::string> write_queue_;
    bool writer_stopping_ = false;
    bool started_ = false;
    bool final_received_ = false;
    bool cancelled_ = false;
    bool cancel_acked_ = false;
    std::string result_;
    std::string error_;
    std::thread reader_;
    std::thread writer_;
};
