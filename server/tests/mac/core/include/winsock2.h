#pragma once

// 测试用的 Winsock 替身：test_chat_cancellation 起一个本地 HTTP 服务器，用的是 BSD socket 的
// Winsock 写法。这里把那几个名字映射回 POSIX，测试源文件不用改。
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdint>

using SOCKET = int;
#define INVALID_SOCKET (-1)
#define SOCKET_ERROR (-1)
#ifndef MAKEWORD
#define MAKEWORD(a, b) (static_cast<unsigned short>(((a) & 0xff) | (((b) & 0xff) << 8)))
#endif
struct WSADATA
{
    int unused = 0;
};
inline int WSAStartup(unsigned short, WSADATA *)
{
    return 0;
}
inline int WSACleanup()
{
    return 0;
}
inline int closesocket(SOCKET socket)
{
    return ::close(socket);
}
using socklen_t_compat = socklen_t;
// Winsock 的 getsockname 长度参数是 int*。
inline int getsockname(SOCKET socket, sockaddr *address, int *length)
{
    socklen_t native = static_cast<socklen_t>(*length);
    const int result = ::getsockname(socket, address, &native);
    *length = static_cast<int>(native);
    return result;
}
