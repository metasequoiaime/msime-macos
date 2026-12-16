// msime_voice_record_probe <out.wav> [seconds]
//
// Manual verification tool for the macOS capture path. The first run from a terminal triggers
// the microphone TCC prompt for the terminal application (the IME bundle asks for itself via
// NSMicrophoneUsageDescription). Without permission CoreAudio delivers silence, so the probe
// also reports the peak level.
#include <msime/voice/audio_capture.h>
#include <msime/voice/wav_writer.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr, "usage: %s <out.wav> [seconds]\n", argv[0]);
        return 2;
    }
    const double seconds = argc > 2 ? std::atof(argv[2]) : 1.0;
    std::mutex mutex;
    std::vector<float> samples;
    std::atomic<unsigned> callbacks{0};
    metasequoia::voice::AudioCapture capture;
    if (!capture.start([&](const float *data, std::size_t frames) {
            ++callbacks;
            std::lock_guard<std::mutex> lock(mutex);
            samples.insert(samples.end(), data, data + frames);
        }))
    {
        std::fprintf(stderr, "capture start failed\n");
        return 1;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(seconds * 1000)));
    capture.stop();
    if (capture.callback_failed())
    {
        std::fprintf(stderr, "capture callback failed\n");
        return 1;
    }
    float peak = 0.0f;
    for (float s : samples)
        peak = std::max(peak, std::fabs(s));
    const auto wav = metasequoia::voice::WavWriter::create_wav(samples);
    std::ofstream out(argv[1], std::ios::binary);
    out.write(reinterpret_cast<const char *>(wav.data()), static_cast<std::streamsize>(wav.size()));
    std::printf("callbacks=%u frames=%zu (%.3f s at 16 kHz) peak=%.4f bytes=%zu\n", callbacks.load(), samples.size(),
                samples.size() / 16000.0, peak, wav.size());
    return samples.empty() ? 1 : 0;
}
