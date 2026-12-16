#pragma once

// macOS 新增：参考实现里几处直接用 WinHTTP 的 GET（云输入、更新清单、模型下载、搭配模型目录）
// 在这里统一换成 libcurl，并且都经 NetworkProxy::ApplyToCurl 按 [network] 配置挑代理。
// 其余本来就用 libcurl 的路径（翻译、AI、凭证测试）保持原样，不经过这里。

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace HttpClient
{
struct Request
{
    std::string method = "GET";
    std::string url;
    std::vector<std::string> headers; // "Name: value"
    std::string body;
    std::string user_agent = "MetasequoiaImeServer/1.0";
    // 对应 WinHttpSetTimeouts 的解析 / 连接 / 发送 / 接收四项：连接超时与「多久收不到数据算超时」。
    long connect_timeout_ms = 10000;
    long receive_timeout_ms = 10000;
    // 整个请求的上限；0 表示不限（大文件下载）。
    long total_timeout_ms = 0;
    // WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS。
    bool follow_redirects = true;
    // 响应体超过这个字节数就中止；0 表示不限。
    std::size_t max_body_bytes = 0;
    // HEAD 请求（CURLOPT_NOBODY）。
    bool head_only = false;
};

struct Response
{
    bool transport_ok = false; // 请求发出去并收到了完整响应
    long status = 0;           // HTTP 状态码
    std::string body;
    std::string error;         // transport_ok == false 时的 curl 错误描述
    long long content_length = -1;
    // 最终响应（跟随重定向之后那一个）的响应头，名字转成小写；同名头保留最后一个。
    std::map<std::string, std::string> headers;

    // 按名字取响应头（不分大小写），没有时返回空串。
    std::string Header(const std::string &name) const;

    bool ok() const
    {
        return transport_ok && status == 200;
    }
};

// 收一块数据就回调一次；返回 false 中止传输。total 是服务端声明的总长，未声明时为 -1。
using ChunkHandler = std::function<bool(const char *data, std::size_t size, long long total)>;

// 整个响应体收进内存。
Response Perform(const Request &request);

// 流式接收：响应体不进 Response::body，逐块交给 on_chunk（只在状态码为 200 时回调）。
Response PerformStreaming(const Request &request, const ChunkHandler &on_chunk);

// URL 编码（RFC 3986 unreserved 之外的字节一律 %XX）。
std::string UrlEncode(const std::string &value);
} // namespace HttpClient
