#pragma once

// Blocking WebSocket client on NSURLSessionWebSocketTask (the system libcurl has no ws/wss
// support). Replaces the WinHTTP WebSocket calls of the Doubao streaming client one to one:
// WinHttpWebSocketCompleteUpgrade -> Connect, WinHttpWebSocketSend -> SendBinary,
// WinHttpWebSocketReceive -> Receive (whole messages), WinHttpWebSocketClose -> Close.
// One sender thread and one receiver thread may use it concurrently, like WinHTTP.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace VoiceInput::Mac
{
struct WebSocketProxy
{
    // system: follow the system proxy settings (NSURLSession default); none: direct;
    // custom: HTTP(S) CONNECT proxy "host:port".
    std::string mode = "system";
    std::string server;
};

class WebSocketConnection
{
  public:
    WebSocketConnection();
    ~WebSocketConnection();
    WebSocketConnection(const WebSocketConnection &) = delete;
    WebSocketConnection &operator=(const WebSocketConnection &) = delete;

    // Blocks until the upgrade completed, failed or timed out. `url` is ws:// or wss://.
    bool Connect(const std::string &url, const std::vector<std::pair<std::string, std::string>> &headers,
                 const WebSocketProxy &proxy, double timeout_seconds);
    // Blocks until the frame was handed to the transport.
    bool SendBinary(const std::uint8_t *data, std::size_t size);
    // Blocks for the next complete message. Returns false once the socket closed or failed.
    bool Receive(std::vector<std::uint8_t> &message);
    // Normal-closure close; idempotent; wakes a blocked Receive.
    void Close();
    // HTTP status of the upgrade response (0 when none), for diagnostics.
    int HandshakeStatus() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace VoiceInput::Mac
