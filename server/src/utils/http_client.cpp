#include "utils/http_client.h"

#include "utils/network_proxy.h"

#include <curl/curl.h>

#include <cctype>
#include <mutex>

namespace HttpClient
{
namespace
{
void EnsureCurlGlobalInit()
{
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

struct TransferState
{
    const Request *request = nullptr;
    Response *response = nullptr;
    const ChunkHandler *on_chunk = nullptr;
    CURL *curl = nullptr;
    bool status_checked = false;
    bool deliver = true;
    std::size_t received = 0;
};

size_t HeaderCallback(char *data, size_t size, size_t count, void *user)
{
    auto *response = static_cast<Response *>(user);
    const size_t bytes = size * count;
    std::string line(data, bytes);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.pop_back();
    // 每个响应（含重定向的中间响应）从状态行开始：只留最后一个响应的头。
    if (line.rfind("HTTP/", 0) == 0)
    {
        response->headers.clear();
        return bytes;
    }
    const size_t colon = line.find(':');
    if (colon == std::string::npos)
        return bytes;
    std::string name = line.substr(0, colon);
    for (char &ch : name)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    size_t begin = colon + 1;
    while (begin < line.size() && (line[begin] == ' ' || line[begin] == '\t'))
        ++begin;
    response->headers[name] = line.substr(begin);
    return bytes;
}

size_t WriteCallback(char *data, size_t size, size_t count, void *user)
{
    auto *state = static_cast<TransferState *>(user);
    const size_t bytes = size * count;
    if (!state->status_checked)
    {
        state->status_checked = true;
        long status = 0;
        curl_easy_getinfo(state->curl, CURLINFO_RESPONSE_CODE, &status);
        state->response->status = status;
        curl_off_t length = -1;
        if (curl_easy_getinfo(state->curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length) == CURLE_OK)
            state->response->content_length = static_cast<long long>(length);
        // 流式接收只把 200 的响应体交出去，错误页照常收进 body，方便调用方报错。
        state->deliver = state->on_chunk == nullptr || status == 200;
    }
    state->received += bytes;
    if (state->request->max_body_bytes != 0 && state->received > state->request->max_body_bytes)
        return 0;
    if (state->on_chunk != nullptr && state->deliver)
        return (*state->on_chunk)(data, bytes, state->response->content_length) ? bytes : 0;
    state->response->body.append(data, bytes);
    return bytes;
}

Response Run(const Request &request, const ChunkHandler *on_chunk)
{
    EnsureCurlGlobalInit();
    Response response;
    CURL *curl = curl_easy_init();
    if (curl == nullptr)
    {
        response.error = "curl_easy_init failed";
        return response;
    }
    TransferState state;
    state.request = &request;
    state.response = &response;
    state.on_chunk = on_chunk;
    state.curl = curl;

    curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, request.user_agent.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, request.follow_redirects ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, request.connect_timeout_ms);
    if (request.total_timeout_ms > 0)
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, request.total_timeout_ms);
    if (request.receive_timeout_ms > 0)
    {
        // 「receive_timeout_ms 内一个字节都没收到」= 超时，对应 WinHTTP 的接收超时。
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, (request.receive_timeout_ms + 999) / 1000);
    }
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &state);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, HeaderCallback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response);
    if (request.head_only)
        curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    if (request.method != "GET")
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());
    if (!request.body.empty() || request.method == "POST")
    {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
    }
    curl_slist *headers = nullptr;
    for (const std::string &header : request.headers)
        headers = curl_slist_append(headers, header.c_str());
    if (headers != nullptr)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    NetworkProxy::ApplyToCurl(curl);

    const CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    response.status = status;
    if (response.content_length < 0)
    {
        curl_off_t length = -1;
        if (curl_easy_getinfo(curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length) == CURLE_OK)
            response.content_length = static_cast<long long>(length);
    }
    response.transport_ok = code == CURLE_OK;
    if (code != CURLE_OK)
        response.error = curl_easy_strerror(code);
    if (headers != nullptr)
        curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return response;
}
} // namespace

std::string Response::Header(const std::string &name) const
{
    std::string key = name;
    for (char &ch : key)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const auto it = headers.find(key);
    return it == headers.end() ? std::string() : it->second;
}

Response Perform(const Request &request)
{
    return Run(request, nullptr);
}

Response PerformStreaming(const Request &request, const ChunkHandler &on_chunk)
{
    return Run(request, &on_chunk);
}

std::string UrlEncode(const std::string &value)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() * 3);
    for (const unsigned char ch : value)
    {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' ||
            ch == '_' || ch == '.' || ch == '~')
        {
            out.push_back(static_cast<char>(ch));
        }
        else
        {
            out.push_back('%');
            out.push_back(kHex[ch >> 4]);
            out.push_back(kHex[ch & 0x0F]);
        }
    }
    return out;
}
} // namespace HttpClient
