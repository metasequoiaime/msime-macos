// Real NSURLSessionWebSocketTask transport (websocket_mac.mm) against an in-process loopback
// WebSocket server. No network, no credentials. Checks: upgrade with custom headers, binary
// send (client frames are masked), whole-message receive including a fragmented server message,
// close wakes a blocked Receive, and a refused connection fails Connect promptly.
#include "voice-input/mac/websocket_mac.h"
#include "loopback_ws_server.h"

#import <Foundation/Foundation.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

struct ServerObservations
{
    std::atomic<bool> saw_api_key{false};
    std::atomic<bool> saw_resource{false};
    std::atomic<bool> client_frame_masked{false};
    std::atomic<bool> got_close{false};
    std::vector<unsigned char> received;
};

void Serve(int listener, ServerObservations &observations)
{
    std::string lower;
    const int fd = AcceptUpgrade(listener, lower);
    if (fd < 0)
        return;
    observations.saw_api_key = lower.find("x-api-key: fixture-key\r\n") != std::string::npos;
    observations.saw_resource = lower.find("x-api-resource-id: fixture.resource\r\n") != std::string::npos;

    unsigned char opcode = 0;
    bool masked = false;
    std::vector<unsigned char> payload;
    if (ReadClientFrame(fd, opcode, payload, masked) && opcode == 0x2)
    {
        observations.client_frame_masked = masked;
        observations.received = payload;
        // Echo whole, then the same bytes as two fragments (binary + continuation).
        SendFrame(fd, 0x2, true, payload);
        const std::size_t half = payload.size() / 2;
        SendFrame(fd, 0x2, false, std::vector<unsigned char>(payload.begin(), payload.begin() + half));
        SendFrame(fd, 0x0, true, std::vector<unsigned char>(payload.begin() + half, payload.end()));
    }
    // Wait for the client's close frame (or EOF).
    while (ReadClientFrame(fd, opcode, payload, masked))
    {
        if (opcode == 0x8)
        {
            observations.got_close = true;
            SendFrame(fd, 0x8, true, payload);
            break;
        }
    }
    close(fd);
}
} // namespace

int main()
{
    @autoreleasepool
    {
        int port = 0;
        const int listener = Listen(port);
        if (listener < 0)
        {
            std::perror("bind/listen");
            return 1;
        }

        ServerObservations observations;
        std::thread server([&] { Serve(listener, observations); });

        VoiceInput::Mac::WebSocketConnection socket_client;
        VoiceInput::Mac::WebSocketProxy direct;
        direct.mode = "none";
        const bool connected = socket_client.Connect(
            "ws://127.0.0.1:" + std::to_string(port) + "/api/v3/sauc/bigmodel_async",
            {{"X-Api-Key", "fixture-key"}, {"X-Api-Resource-Id", "fixture.resource"}}, direct, 5.0);
        Check(connected, "upgrade completes against the loopback server");
        Check(socket_client.HandshakeStatus() == 101, "handshake status is 101");

        std::vector<std::uint8_t> packet(300);
        for (std::size_t i = 0; i < packet.size(); ++i)
            packet[i] = static_cast<std::uint8_t>(i * 7);
        packet[5] = 0; // binary with NUL bytes
        Check(socket_client.SendBinary(packet.data(), packet.size()), "binary frame is sent");

        std::vector<std::uint8_t> message;
        Check(socket_client.Receive(message) && message == packet, "whole binary message is received");
        Check(socket_client.Receive(message) && message == packet, "fragmented message is reassembled");

        // A blocked receive must wake when the socket is closed from another thread.
        std::atomic<bool> receive_returned{false};
        std::atomic<bool> receive_result{true};
        std::thread receiver([&] {
            std::vector<std::uint8_t> ignored;
            receive_result = socket_client.Receive(ignored);
            receive_returned = true;
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        socket_client.Close();
        for (int i = 0; i < 100 && !receive_returned; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        Check(receive_returned.load() && !receive_result.load(), "Close wakes a blocked Receive with failure");
        receiver.join();
        Check(!socket_client.SendBinary(packet.data(), packet.size()), "send after close fails");
        server.join();
        close(listener);

        Check(observations.saw_api_key && observations.saw_resource, "custom upgrade headers reach the server");
        Check(observations.client_frame_masked, "client frames are masked");
        Check(observations.received == std::vector<unsigned char>(packet.begin(), packet.end()),
              "server receives the exact payload");

        // Connection refused: Connect fails well before its timeout.
        const int closed_listener = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in closed_address{};
        closed_address.sin_family = AF_INET;
        closed_address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(closed_listener, reinterpret_cast<sockaddr *>(&closed_address), sizeof(closed_address));
        socklen_t closed_length = sizeof(closed_address);
        getsockname(closed_listener, reinterpret_cast<sockaddr *>(&closed_address), &closed_length);
        const int closed_port = ntohs(closed_address.sin_port);
        close(closed_listener);
        const auto started = std::chrono::steady_clock::now();
        VoiceInput::Mac::WebSocketConnection refused;
        const bool refused_connected =
            refused.Connect("ws://127.0.0.1:" + std::to_string(closed_port) + "/", {}, direct, 8.0);
        const auto elapsed = std::chrono::steady_clock::now() - started;
        Check(!refused_connected && elapsed < std::chrono::seconds(5), "refused connection fails promptly");
    }
    return g_failures == 0 ? 0 : 1;
}
