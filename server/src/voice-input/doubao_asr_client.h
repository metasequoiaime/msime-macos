#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <vector>

// Streams 16 kHz mono PCM to Doubao ASR while the microphone is recording.
// Finish() sends the protocol's negative final sequence and returns the final transcript.
class DoubaoAsrClient
{
  public:
    using TranscriptCallback = std::function<void(const std::string &)>;

    // legacy_auth selects the old console's App ID + Access Token headers. Otherwise the new
    // console's single API Key is sent as X-Api-Key and app_key is ignored.
    // request_options 是 full client request 的 request 段（VoiceInput::BuildDoubaoRequestOptions）。
    // macOS：参考实现直接收 VoiceInputConfig；这里保留端点与鉴权参数，只把请求选项换成参考实现同一份构造。
    DoubaoAsrClient(std::string endpoint, bool legacy_auth, std::string app_key, std::string access_key,
                    std::string resource_id, nlohmann::json request_options,
                    TranscriptCallback transcript_callback = {});
    ~DoubaoAsrClient();

    DoubaoAsrClient(const DoubaoAsrClient &) = delete;
    DoubaoAsrClient &operator=(const DoubaoAsrClient &) = delete;

    bool Start();
    void PushFloatSamples(const float *samples, std::size_t count);
    std::string Finish();
    std::string LastError() const;
    void Cancel();

    static std::string TestCredentials(const std::string &endpoint, bool legacy_auth, const std::string &app_key,
                                       const std::string &access_key, const std::string &resource_id);

  private:
    void Run();

    std::string endpoint_;
    bool legacy_auth_ = false;
    std::string app_key_;
    std::string access_key_;
    std::string resource_id_;
    nlohmann::json request_options_;
    TranscriptCallback transcript_callback_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::vector<std::uint8_t>> audio_queue_;
    bool finishing_ = false;
    bool canceled_ = false;
    bool started_ = false;
    std::thread worker_;
    std::string result_;
    std::string error_;
};
