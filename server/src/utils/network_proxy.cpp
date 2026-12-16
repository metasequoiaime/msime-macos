#include "utils/network_proxy.h"

#include "config/ime_config.h"
#include "platform/mac/string_convert.h"
#include "platform/mac/system_settings.h"

#include <cwctype>

namespace NetworkProxy
{
namespace
{

// 本机地址永远直连：自建的翻译/大模型服务常跑在 localhost，让它们绕回代理只会失败。
constexpr char kCurlNoProxy[] = "localhost,127.0.0.1,::1";

std::string Narrow(const std::wstring &wide)
{
    return msime::text::WideToUtf8(wide);
}

// custom 模式且地址有效时返回 host:port，否则空串（空串 = 走 system 或 none 的逻辑）。
std::string CustomServer(const NetworkProxyConfig &config)
{
    return config.mode == "custom" ? config.server : std::string();
}

} // namespace

std::string PickHttpsProxyFromWindowsList(const std::wstring &proxy_list)
{
    std::string plain;
    std::string https;
    std::string http;
    size_t pos = 0;
    while (pos < proxy_list.size())
    {
        size_t end = pos;
        while (end < proxy_list.size() && proxy_list[end] != L';' && !std::iswspace(proxy_list[end]))
            ++end;
        const std::wstring entry = proxy_list.substr(pos, end - pos);
        pos = end + 1;
        if (entry.empty())
            continue;
        const size_t equals = entry.find(L'=');
        if (equals == std::wstring::npos)
        {
            if (plain.empty())
                plain = NormalizeNetworkProxyServer(Narrow(entry));
            continue;
        }
        std::wstring scheme = entry.substr(0, equals);
        for (wchar_t &ch : scheme)
            ch = static_cast<wchar_t>(std::towlower(ch));
        const std::string server = NormalizeNetworkProxyServer(Narrow(entry.substr(equals + 1)));
        if (scheme == L"https" && https.empty())
            https = server;
        else if (scheme == L"http" && http.empty())
            http = server;
    }
    if (!plain.empty())
        return plain;
    return https.empty() ? http : https;
}

std::string PickHttpsProxyFromSystemSettings(const msime::mac::SystemProxySettings &settings)
{
    const auto entry = [](bool enabled, const std::string &host, int port) -> std::string {
        if (!enabled || host.empty() || port <= 0)
            return {};
        // IPv6 字面量要加方括号，才能和端口拼成 NormalizeNetworkProxyServer 认的 host:port。
        const bool ipv6 = host.find(':') != std::string::npos && host.front() != '[';
        return NormalizeNetworkProxyServer((ipv6 ? "[" + host + "]" : host) + ":" + std::to_string(port));
    };
    std::string https = entry(settings.https_enabled, settings.https_host, settings.https_port);
    if (!https.empty())
        return https;
    return entry(settings.http_enabled, settings.http_host, settings.http_port);
}

// 当前用户的静态系统代理（系统设置 → 网络 → 代理里手动填的那一项）。PAC 与自动发现不在这里
// 解析：libcurl 没有 PAC 引擎。
std::string SystemStaticProxy()
{
    return PickHttpsProxyFromSystemSettings(msime::mac::ReadSystemProxySettings());
}

void ApplyToCurl(CURL *curl)
{
    if (curl == nullptr)
        return;
    const NetworkProxyConfig config = GetConfiguredNetworkProxy();
    std::string server = CustomServer(config);
    if (server.empty() && config.mode == "none")
    {
        // 空串是 libcurl 约定的「显式不用代理」，连 HTTPS_PROXY 等环境变量一并屏蔽。
        curl_easy_setopt(curl, CURLOPT_PROXY, "");
        return;
    }
    if (server.empty())
        server = SystemStaticProxy();
    if (server.empty())
        return; // 系统没设静态代理：保持 libcurl 默认（直连，或沿用环境变量）。
    const std::string url = "http://" + server;
    curl_easy_setopt(curl, CURLOPT_PROXY, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOPROXY, kCurlNoProxy);
}

} // namespace NetworkProxy
