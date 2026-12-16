#pragma once

// Minimal RFC 6455 loopback server for the macOS WebSocket tests (no TLS, one client).
#include <CommonCrypto/CommonDigest.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

namespace loopback_ws
{
inline std::string Base64(const unsigned char *data, std::size_t size)
{
    static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < size; i += 3)
    {
        const unsigned v = (data[i] << 16) | ((i + 1 < size ? data[i + 1] : 0) << 8) | (i + 2 < size ? data[i + 2] : 0);
        out.push_back(table[(v >> 18) & 63]);
        out.push_back(table[(v >> 12) & 63]);
        out.push_back(i + 1 < size ? table[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < size ? table[v & 63] : '=');
    }
    return out;
}

inline bool ReadExact(int fd, void *buffer, std::size_t size)
{
    auto *out = static_cast<unsigned char *>(buffer);
    while (size)
    {
        const ssize_t n = recv(fd, out, size, 0);
        if (n <= 0)
            return false;
        out += n;
        size -= static_cast<std::size_t>(n);
    }
    return true;
}

inline void WriteAll(int fd, const void *data, std::size_t size)
{
    const auto *in = static_cast<const unsigned char *>(data);
    while (size)
    {
        const ssize_t n = send(fd, in, size, 0);
        if (n <= 0)
            return;
        in += n;
        size -= static_cast<std::size_t>(n);
    }
}

inline void SendFrame(int fd, unsigned char opcode, bool fin, const std::vector<unsigned char> &payload)
{
    std::vector<unsigned char> frame;
    frame.push_back(static_cast<unsigned char>((fin ? 0x80 : 0) | opcode));
    if (payload.size() < 126)
        frame.push_back(static_cast<unsigned char>(payload.size()));
    else
    {
        frame.push_back(126);
        frame.push_back(static_cast<unsigned char>(payload.size() >> 8));
        frame.push_back(static_cast<unsigned char>(payload.size()));
    }
    frame.insert(frame.end(), payload.begin(), payload.end());
    WriteAll(fd, frame.data(), frame.size());
}

inline bool ReadClientFrame(int fd, unsigned char &opcode, std::vector<unsigned char> &payload, bool &masked)
{
    unsigned char header[2];
    if (!ReadExact(fd, header, 2))
        return false;
    opcode = header[0] & 0x0f;
    masked = (header[1] & 0x80) != 0;
    std::uint64_t length = header[1] & 0x7f;
    if (length == 126)
    {
        unsigned char ext[2];
        if (!ReadExact(fd, ext, 2))
            return false;
        length = (ext[0] << 8) | ext[1];
    }
    else if (length == 127)
    {
        unsigned char ext[8];
        if (!ReadExact(fd, ext, 8))
            return false;
        length = 0;
        for (unsigned char byte : ext)
            length = (length << 8) | byte;
    }
    unsigned char mask[4]{};
    if (masked && !ReadExact(fd, mask, 4))
        return false;
    payload.resize(length);
    if (length && !ReadExact(fd, payload.data(), length))
        return false;
    for (std::size_t i = 0; i < payload.size(); ++i)
        payload[i] ^= mask[i % 4];
    return true;
}


// Listening loopback socket on an ephemeral port.
inline int Listen(int &port)
{
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 || listen(listener, 1) != 0)
        return -1;
    socklen_t length = sizeof(address);
    getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length);
    port = ntohs(address.sin_port);
    return listener;
}

// Accepts one client and completes the upgrade. Returns the connection fd (or -1) and the raw
// request with lower-cased header text in `lower_request`.
inline int AcceptUpgrade(int listener, std::string &lower_request)
{
    const int fd = accept(listener, nullptr, nullptr);
    if (fd < 0)
        return -1;
    std::string request;
    char ch = 0;
    while (request.find("\r\n\r\n") == std::string::npos && recv(fd, &ch, 1, 0) == 1)
        request.push_back(ch);
    lower_request = request;
    for (char &c : lower_request)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const std::string marker = "sec-websocket-key: ";
    const auto pos = lower_request.find(marker);
    std::string key = pos == std::string::npos ? "" : request.substr(pos + marker.size());
    key = key.substr(0, key.find("\r\n"));
    const std::string accept_source = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    unsigned char digest[CC_SHA1_DIGEST_LENGTH];
    CC_SHA1(accept_source.data(), static_cast<CC_LONG>(accept_source.size()), digest);
    const std::string response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                 "Sec-WebSocket-Accept: " +
                                 Base64(digest, sizeof(digest)) + "\r\n\r\n";
    WriteAll(fd, response.data(), response.size());
    return fd;
}
} // namespace loopback_ws
