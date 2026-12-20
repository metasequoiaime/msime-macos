#include "doubao_asr_client.h"
#include "config/ime_config.h"
#include "voice_providers.h"
#include "mac/websocket_mac.h"

#include <nlohmann/json.hpp>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <iomanip>
#include <memory>
#include <random>
#include <sstream>
#include <utility>

namespace
{
constexpr std::size_t kPcmChunkBytes = 6400; // 200 ms, 16 kHz, signed 16-bit mono.

// macOS: NSURLSessionWebSocketTask behind a blocking wrapper replaces WinHTTP's WebSocket API.
using WebSocket = VoiceInput::Mac::WebSocketConnection;

std::string MakeRequestId()
{
    std::array<std::uint8_t, 16> bytes{};
    std::random_device random;
    for (auto &byte : bytes)
        byte = static_cast<std::uint8_t>(random());
    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0f) | 0x40);
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3f) | 0x80);
    std::ostringstream stream;
    stream << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < bytes.size(); ++i)
    {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            stream << '-';
        stream << std::setw(2) << static_cast<unsigned>(bytes[i]);
    }
    return stream.str();
}

void AppendBigEndian32(std::vector<std::uint8_t> &output, std::int32_t value)
{
    const auto unsigned_value = static_cast<std::uint32_t>(value);
    output.push_back(static_cast<std::uint8_t>(unsigned_value >> 24));
    output.push_back(static_cast<std::uint8_t>(unsigned_value >> 16));
    output.push_back(static_cast<std::uint8_t>(unsigned_value >> 8));
    output.push_back(static_cast<std::uint8_t>(unsigned_value));
}

std::uint32_t ReadBigEndian32(const std::uint8_t *data)
{
    return (static_cast<std::uint32_t>(data[0]) << 24) | (static_cast<std::uint32_t>(data[1]) << 16) |
           (static_cast<std::uint32_t>(data[2]) << 8) | static_cast<std::uint32_t>(data[3]);
}

std::vector<std::uint8_t> GzipCompress(const std::uint8_t *data, std::size_t size)
{
    z_stream stream{};
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, MAX_WBITS + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return {};
    const std::size_t compressed_capacity = static_cast<std::size_t>(compressBound(static_cast<uLong>(size))) + 32;
    std::vector<std::uint8_t> output((std::max)(std::size_t{64}, compressed_capacity));
    stream.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(data));
    stream.avail_in = static_cast<uInt>(size);
    stream.next_out = output.data();
    stream.avail_out = static_cast<uInt>(output.size());
    const int status = deflate(&stream, Z_FINISH);
    if (status != Z_STREAM_END)
    {
        deflateEnd(&stream);
        return {};
    }
    output.resize(stream.total_out);
    deflateEnd(&stream);
    return output;
}

std::vector<std::uint8_t> GzipDecompress(const std::uint8_t *data, std::size_t size)
{
    z_stream stream{};
    if (inflateInit2(&stream, MAX_WBITS + 16) != Z_OK)
        return {};
    stream.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(data));
    stream.avail_in = static_cast<uInt>(size);
    std::vector<std::uint8_t> output;
    std::array<std::uint8_t, 8192> buffer{};
    int status = Z_OK;
    while (status == Z_OK)
    {
        stream.next_out = buffer.data();
        stream.avail_out = static_cast<uInt>(buffer.size());
        status = inflate(&stream, Z_NO_FLUSH);
        output.insert(output.end(), buffer.begin(),
                      buffer.begin() + static_cast<std::ptrdiff_t>(buffer.size() - stream.avail_out));
    }
    inflateEnd(&stream);
    return status == Z_STREAM_END ? output : std::vector<std::uint8_t>{};
}

std::vector<std::uint8_t> BuildPacket(std::uint8_t message_type, std::uint8_t flags, std::int32_t sequence,
                                      const std::uint8_t *payload, std::size_t payload_size)
{
    const auto compressed = GzipCompress(payload, payload_size);
    if (compressed.empty())
        return {};
    std::vector<std::uint8_t> packet;
    packet.reserve(12 + compressed.size());
    packet.push_back(0x11); // Protocol v1, 4-byte header.
    packet.push_back(static_cast<std::uint8_t>((message_type << 4) | flags));
    packet.push_back(0x11); // JSON serialization + gzip (also required by the audio frame protocol).
    packet.push_back(0x00);
    AppendBigEndian32(packet, sequence);
    AppendBigEndian32(packet, static_cast<std::int32_t>(compressed.size()));
    packet.insert(packet.end(), compressed.begin(), compressed.end());
    return packet;
}

bool SendBinary(WebSocket *websocket, const std::vector<std::uint8_t> &packet)
{
    return !packet.empty() && websocket->SendBinary(packet.data(), packet.size());
}

struct ParsedResponse
{
    bool last = false;
    int code = 0;
    std::string text;
};

// bigmodel_async returns "result" as an object; bigmodel_nostream documents it as a list of
// segments. Accept either shape so one parser covers both endpoints.
std::string ExtractTranscript(const nlohmann::json &body)
{
    if (!body.is_object() || !body.contains("result"))
        return {};
    const auto &result = body["result"];
    if (result.is_object())
        return result.value("text", std::string());
    if (!result.is_array())
        return {};
    std::string text;
    for (const auto &segment : result)
    {
        if (segment.is_object())
            text += segment.value("text", std::string());
    }
    return text;
}

ParsedResponse ParseResponse(const std::vector<std::uint8_t> &message)
{
    ParsedResponse response;
    if (message.size() < 4)
        return response;
    const std::size_t header_size = (message[0] & 0x0f) * 4;
    if (header_size > message.size())
        return response;
    const std::uint8_t message_type = message[1] >> 4;
    const std::uint8_t flags = message[1] & 0x0f;
    const std::uint8_t serialization = message[2] >> 4;
    const std::uint8_t compression = message[2] & 0x0f;
    response.last = (flags & 0x02) != 0;
    std::size_t offset = header_size;
    if (flags & 0x01)
        offset += 4;
    if (flags & 0x04)
        offset += 4;
    if (offset > message.size())
        return response;
    std::size_t payload_size = 0;
    if (message_type == 0x09)
    {
        if (offset + 4 > message.size())
            return response;
        payload_size = ReadBigEndian32(message.data() + offset);
        offset += 4;
    }
    else if (message_type == 0x0f)
    {
        if (offset + 8 > message.size())
            return response;
        response.code = static_cast<int>(ReadBigEndian32(message.data() + offset));
        payload_size = ReadBigEndian32(message.data() + offset + 4);
        offset += 8;
    }
    else
        return response;
    payload_size = (std::min)(payload_size, message.size() - offset);
    std::vector<std::uint8_t> payload(message.begin() + static_cast<std::ptrdiff_t>(offset),
                                      message.begin() + static_cast<std::ptrdiff_t>(offset + payload_size));
    if (compression == 0x01)
        payload = GzipDecompress(payload.data(), payload.size());
    if (serialization != 0x01 || payload.empty())
        return response;
    try
    {
        const auto json = nlohmann::json::parse(payload.begin(), payload.end());
        response.text = ExtractTranscript(json);
        if (response.text.empty() && json.contains("payload_msg"))
            response.text = ExtractTranscript(json["payload_msg"]);
    }
    catch (...)
    {
    }
    return response;
}

// NSURLSession hands over whole messages; fragments are reassembled by the system.
bool ReceiveMessage(WebSocket *websocket, std::vector<std::uint8_t> &message)
{
    return websocket->Receive(message);
}

std::unique_ptr<WebSocket> ConnectWebSocket(const std::string &endpoint, bool legacy_auth, const std::string &app_key,
                                            const std::string &access_key, const std::string &resource_id)
{
    std::vector<std::pair<std::string, std::string>> headers;
    if (legacy_auth)
    {
        // Legacy console: App ID/App Key plus Access Token. Secret Key is not used.
        headers.emplace_back("X-Api-App-Key", app_key);
        headers.emplace_back("X-Api-Access-Key", access_key);
    }
    else
    {
        // New console: one API Key, no App ID. Any stale app_key in the config is deliberately ignored.
        headers.emplace_back("X-Api-Key", access_key);
    }
    headers.emplace_back("X-Api-Resource-Id", resource_id);
    headers.emplace_back("X-Api-Request-Id", MakeRequestId());
    headers.emplace_back("User-Agent", "MetasequoiaImeServer/1.0");
    // Same [network] proxy policy as NetworkProxy::OpenWinHttpSession on Windows.
    const NetworkProxyConfig proxy_config = GetConfiguredNetworkProxy();
    VoiceInput::Mac::WebSocketProxy proxy;
    proxy.mode = proxy_config.mode;
    proxy.server = proxy_config.server;
    auto websocket = std::make_unique<WebSocket>();
    // WinHttpSetTimeouts(10 s resolve/connect/send) in the reference.
    if (!websocket->Connect(endpoint, headers, proxy, 10.0))
        return nullptr;
    return websocket;
}
} // namespace

DoubaoAsrClient::DoubaoAsrClient(std::string endpoint, bool legacy_auth, std::string app_key, std::string access_key,
                                 std::string resource_id, nlohmann::json request_options,
                                 TranscriptCallback transcript_callback)
    : endpoint_(std::move(endpoint)), legacy_auth_(legacy_auth), app_key_(std::move(app_key)),
      access_key_(std::move(access_key)), resource_id_(std::move(resource_id)),
      request_options_(std::move(request_options)), transcript_callback_(std::move(transcript_callback))
{
}

DoubaoAsrClient::~DoubaoAsrClient()
{
    Cancel();
}

bool DoubaoAsrClient::Start()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (started_ || endpoint_.empty() || access_key_.empty() || resource_id_.empty())
        return false;
    started_ = true;
    worker_ = std::thread(&DoubaoAsrClient::Run, this);
    return true;
}

void DoubaoAsrClient::PushFloatSamples(const float *samples, std::size_t count)
{
    if (!samples || !count)
        return;
    std::vector<std::uint8_t> pcm;
    pcm.reserve(count * 2);
    for (std::size_t i = 0; i < count; ++i)
    {
        const float clamped = (std::max)(-1.0f, (std::min)(1.0f, samples[i]));
        const auto value = static_cast<std::int16_t>(clamped * 32767.0f);
        pcm.push_back(static_cast<std::uint8_t>(value));
        pcm.push_back(static_cast<std::uint8_t>(static_cast<std::uint16_t>(value) >> 8));
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!started_ || finishing_ || canceled_)
            return;
        audio_queue_.push_back(std::move(pcm));
    }
    cv_.notify_one();
}

std::string DoubaoAsrClient::Finish()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        finishing_ = true;
    }
    cv_.notify_one();
    if (worker_.joinable())
        worker_.join();
    std::lock_guard<std::mutex> lock(mutex_);
    return result_;
}

std::string DoubaoAsrClient::LastError() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

void DoubaoAsrClient::Cancel()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        canceled_ = true;
    }
    cv_.notify_one();
    if (worker_.joinable())
        worker_.join();
}

std::string DoubaoAsrClient::TestCredentials(const std::string &endpoint, bool legacy_auth, const std::string &app_key,
                                             const std::string &access_key, const std::string &resource_id)
{
    DoubaoAsrClient client(endpoint, legacy_auth, app_key, access_key, resource_id,
                           VoiceInput::BuildDoubaoRequestOptions(VoiceInputConfig{}));
    if (!client.Start())
        return "凭据或接口地址不完整。";
    std::vector<float> silence(16000, 0.0f);
    client.PushFloatSamples(silence.data(), silence.size());
    client.Finish();
    return client.LastError();
}

void DoubaoAsrClient::Run()
{
    const std::unique_ptr<WebSocket> websocket =
        ConnectWebSocket(endpoint_, legacy_auth_, app_key_, access_key_, resource_id_);
    if (!websocket)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = legacy_auth_ ? "无法连接豆包语音识别。请检查 App ID、Access Token 和接口地址。"
                              : "无法连接豆包语音识别。请检查 API Key 和接口地址。";
        cv_.notify_all();
        return;
    }

    // The request options (silence split, ITN, punctuation, enable_nonstream...) come from
    // VoiceInput::BuildDoubaoRequestOptions.
    const nlohmann::json request_json = {
        {"user", {{"uid", "metasequoia-ime"}}},
        {"audio", {{"format", "pcm"}, {"codec", "raw"}, {"rate", 16000}, {"bits", 16}, {"channel", 1}}},
        {"request", request_options_}};
    const std::string request_text = request_json.dump();
    std::int32_t sequence = 1;
    if (!SendBinary(websocket.get(),
                    BuildPacket(0x01, 0x01, sequence++, reinterpret_cast<const std::uint8_t *>(request_text.data()),
                                request_text.size())))
    {
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = "豆包语音识别握手失败。";
        cv_.notify_all();
        return;
    }

    // Like WinHTTP, the wrapper supports one concurrent send and one concurrent receive.
    // Receiving here, instead of waiting for Finish(), makes partial ASR text available live.
    std::thread receiver([this, websocket_handle = websocket.get()] {
        std::vector<std::uint8_t> message;
        std::string last_notified_text;
        while (ReceiveMessage(websocket_handle, message))
        {
            const ParsedResponse response = ParseResponse(message);
            TranscriptCallback callback;
            bool stop = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!response.text.empty())
                {
                    result_ = response.text;
                    if (response.text != last_notified_text)
                    {
                        last_notified_text = response.text;
                        callback = transcript_callback_;
                    }
                }
                if (response.last || response.code != 0)
                {
                    if (response.code != 0 && error_.empty())
                        error_ = "豆包语音识别失败（code " + std::to_string(response.code) + "）。请检查 Access Token。";
                    cv_.notify_all();
                    stop = true;
                }
            }
            if (callback)
                callback(response.text);
            if (stop)
                break;
        }
    });

    auto close_and_join_receiver = [&] {
        websocket->Close();
        if (receiver.joinable())
            receiver.join();
    };

    std::vector<std::uint8_t> pending;
    for (;;)
    {
        bool finishing = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return canceled_ || finishing_ || !audio_queue_.empty(); });
            if (canceled_)
            {
                lock.unlock();
                close_and_join_receiver();
                return;
            }
            while (!audio_queue_.empty())
            {
                auto chunk = std::move(audio_queue_.front());
                audio_queue_.pop_front();
                pending.insert(pending.end(), chunk.begin(), chunk.end());
            }
            finishing = finishing_;
        }
        while (pending.size() >= kPcmChunkBytes && !finishing)
        {
            if (!SendBinary(websocket.get(), BuildPacket(0x02, 0x01, sequence++, pending.data(), kPcmChunkBytes)))
            {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (error_.empty())
                        error_ = "豆包语音识别连接已断开。";
                    cv_.notify_all();
                }
                close_and_join_receiver();
                return;
            }
            pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(kPcmChunkBytes));
        }
        if (!finishing)
            continue;
        // Drain complete chunks, leaving the final chunk for the negative sequence packet.
        while (pending.size() > kPcmChunkBytes)
        {
            if (!SendBinary(websocket.get(), BuildPacket(0x02, 0x01, sequence++, pending.data(), kPcmChunkBytes)))
            {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (error_.empty())
                        error_ = "豆包语音识别连接已断开。";
                    cv_.notify_all();
                }
                close_and_join_receiver();
                return;
            }
            pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(kPcmChunkBytes));
        }
        const std::int32_t last_sequence = -sequence;
        if (!SendBinary(websocket.get(), BuildPacket(0x02, 0x03, last_sequence, pending.data(), pending.size())))
        {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (error_.empty())
                    error_ = "豆包语音识别连接已断开。";
                cv_.notify_all();
            }
            close_and_join_receiver();
            return;
        }
        break;
    }
    if (receiver.joinable())
        receiver.join();
    websocket->Close();
}
