// DoubaoAsrClient end to end over the real NSURLSession WebSocket transport against a loopback
// server that speaks the Doubao binary protocol (4-byte header, big-endian sequence/size, gzip
// JSON). No credentials, no network.
#include "voice-input/doubao_asr_client.h"
#include "voice-input/voice_providers.h"
#include "config/ime_config.h"
#include "loopback_ws_server.h"

#include <zlib.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace loopback_ws;

namespace
{
int g_failures = 0;
void Check(bool ok, const char *label)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok)
        ++g_failures;
}

std::vector<unsigned char> Gzip(const std::string &text)
{
    z_stream stream{};
    deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY);
    std::vector<unsigned char> out(compressBound(static_cast<uLong>(text.size())) + 64);
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(text.data()));
    stream.avail_in = static_cast<uInt>(text.size());
    stream.next_out = out.data();
    stream.avail_out = static_cast<uInt>(out.size());
    deflate(&stream, Z_FINISH);
    out.resize(stream.total_out);
    deflateEnd(&stream);
    return out;
}

std::string Gunzip(const unsigned char *data, std::size_t size)
{
    z_stream stream{};
    inflateInit2(&stream, MAX_WBITS + 16);
    stream.next_in = const_cast<Bytef *>(data);
    stream.avail_in = static_cast<uInt>(size);
    std::string out;
    std::array<char, 4096> buffer{};
    int status = Z_OK;
    while (status == Z_OK)
    {
        stream.next_out = reinterpret_cast<Bytef *>(buffer.data());
        stream.avail_out = buffer.size();
        status = inflate(&stream, Z_NO_FLUSH);
        out.append(buffer.data(), buffer.size() - stream.avail_out);
    }
    inflateEnd(&stream);
    return out;
}

std::uint32_t Be32(const unsigned char *p)
{
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
}

void PutBe32(std::vector<unsigned char> &out, std::uint32_t v)
{
    out.push_back(v >> 24);
    out.push_back(v >> 16);
    out.push_back(v >> 8);
    out.push_back(v);
}

// Full server response: type 0x9, flags 0x1 (sequence) | 0x2 (last).
std::vector<unsigned char> ServerResponse(std::int32_t sequence, bool last, const std::string &text)
{
    const auto payload = Gzip("{\"result\":{\"text\":\"" + text + "\"}}");
    std::vector<unsigned char> packet{0x11, static_cast<unsigned char>(0x90 | 0x01 | (last ? 0x02 : 0)), 0x11, 0x00};
    PutBe32(packet, static_cast<std::uint32_t>(sequence));
    PutBe32(packet, static_cast<std::uint32_t>(payload.size()));
    packet.insert(packet.end(), payload.begin(), payload.end());
    return packet;
}

struct Observed
{
    std::atomic<bool> api_key{false};
    std::atomic<bool> request_json_ok{false};
    std::atomic<int> audio_packets{0};
    std::atomic<std::size_t> audio_bytes{0};
    std::atomic<bool> negative_last{false};
};

void Serve(int listener, Observed &observed)
{
    std::string lower;
    const int fd = AcceptUpgrade(listener, lower);
    if (fd < 0)
        return;
    observed.api_key = lower.find("x-api-key: fixture-api-key\r\n") != std::string::npos &&
                       lower.find("x-api-resource-id: volc.fixture\r\n") != std::string::npos;
    unsigned char opcode = 0;
    bool masked = false;
    std::vector<unsigned char> frame;
    while (ReadClientFrame(fd, opcode, frame, masked))
    {
        if (opcode == 0x8)
            break;
        if (opcode != 0x2 || frame.size() < 12)
            continue;
        const unsigned type = frame[1] >> 4;
        const unsigned flags = frame[1] & 0x0f;
        const auto sequence = static_cast<std::int32_t>(Be32(frame.data() + 4));
        const std::uint32_t size = Be32(frame.data() + 8);
        const std::string body = Gunzip(frame.data() + 12, size);
        if (type == 0x1)
        {
            observed.request_json_ok = body.find("\"format\":\"pcm\"") != std::string::npos &&
                                       body.find("\"rate\":16000") != std::string::npos;
            continue;
        }
        if (type != 0x2)
            continue;
        ++observed.audio_packets;
        observed.audio_bytes += body.size();
        const bool last = (flags & 0x02) != 0;
        if (last)
        {
            observed.negative_last = sequence < 0;
            SendFrame(fd, 0x2, true, ServerResponse(sequence, true, "final transcript"));
        }
        else
        {
            SendFrame(fd, 0x2, true, ServerResponse(sequence, false, "partial " + std::to_string(sequence)));
        }
    }
    close(fd);
}
} // namespace

// Link-time substitute for the [network] config read.
NetworkProxyConfig GetConfiguredNetworkProxy()
{
    NetworkProxyConfig config;
    config.mode = "none";
    return config;
}

int main()
{
    int port = 0;
    const int listener = Listen(port);
    if (listener < 0)
        return 1;
    Observed observed;
    std::thread server([&] { Serve(listener, observed); });

    std::mutex partial_mutex;
    std::vector<std::string> partials;
    DoubaoAsrClient client("ws://127.0.0.1:" + std::to_string(port) + "/api/v3/sauc/bigmodel_async", false, "",
                           "fixture-api-key", "volc.fixture", VoiceInput::BuildDoubaoRequestOptions(VoiceInputConfig{}),
                           [&](const std::string &text) {
                               std::lock_guard<std::mutex> lock(partial_mutex);
                               partials.push_back(text);
                           });
    Check(client.Start(), "client starts");
    // 0.7 s of a quiet tone: three full 200 ms chunks plus a tail for the final packet.
    std::vector<float> samples(11200);
    for (std::size_t i = 0; i < samples.size(); ++i)
        samples[i] = (i % 32 < 16) ? 0.1f : -0.1f;
    for (std::size_t offset = 0; offset < samples.size(); offset += 1600)
    {
        client.PushFloatSamples(samples.data() + offset, 1600);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const std::string result = client.Finish();
    server.join();
    close(listener);

    Check(observed.api_key, "new-console auth headers are sent on the upgrade");
    Check(observed.request_json_ok, "full client request carries the pcm/16 kHz audio spec");
    Check(observed.audio_bytes == samples.size() * 2, "all PCM bytes are streamed as 16-bit");
    Check(observed.audio_packets >= 2, "audio is split into 200 ms packets");
    Check(observed.negative_last, "final audio packet carries the negative sequence");
    Check(result == "final transcript", "Finish returns the last server transcript");
    Check(client.LastError().empty(), "no error is reported");
    {
        std::lock_guard<std::mutex> lock(partial_mutex);
        Check(!partials.empty() && partials.back() == "final transcript", "live partials reach the callback");
    }

    // Unreachable endpoint: Finish reports the connection error without hanging.
    DoubaoAsrClient refused("ws://127.0.0.1:1/never", false, "", "k", "r",
                            VoiceInput::BuildDoubaoRequestOptions(VoiceInputConfig{}));
    Check(refused.Start(), "refused client starts its worker");
    refused.Finish();
    Check(!refused.LastError().empty(), "connection failure is reported");
    return g_failures == 0 ? 0 : 1;
}
