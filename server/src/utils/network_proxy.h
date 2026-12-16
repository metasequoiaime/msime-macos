#pragma once

// 出站请求的代理接入点。Server 侧所有联网路径（云输入、octagram 模型下载、AI 联想、翻译、
// 语音识别与润色、设置页的凭证测试）都经这里按 [network] 配置挑代理，不要在调用点各自
// 依赖 libcurl 的默认值：
//
// - system：libcurl 本身不读系统设置，这里取当前用户的静态系统代理补上。macOS 上读
//   「系统设置 → 网络 → 代理」（CFNetworkCopySystemProxySettings），优先「安全网页代理(HTTPS)」，
//   其次「网页代理(HTTP)」；PAC 脚本与自动发现不解析（与参考实现一致）。
// - none：显式直连，连环境变量里的代理也不用。
// - custom：用配置里的 HTTP 代理（host:port）。地址为空时按 system 处理。
//
// 每次请求现读配置：设置页改完立刻生效，不需要重启 Server。
//
// macOS：参考实现还有 OpenWinHttpSession（WinHttpOpen 的替身）。本仓不用 WinHTTP，所有 HTTP
// 走 libcurl（utils/http_client.h），该函数已移除。

#include <curl/curl.h>

#include <string>

namespace msime::mac
{
struct SystemProxySettings;
}

namespace NetworkProxy
{

// 给 curl 句柄设好 CURLOPT_PROXY / CURLOPT_NOPROXY。
void ApplyToCurl(CURL *curl);

// 从 Windows 代理字符串（"host:port" 或 "http=a:1;https=b:2;socks=c:3"）里挑出给 HTTPS
// 请求用的 HTTP 代理，返回 host:port；没有可用项时返回空串。暴露出来供测试（以及从 Windows
// 迁来的配置里手填的这种写法）。
std::string PickHttpsProxyFromWindowsList(const std::wstring &proxy_list);

// macOS 系统代理设置里给 HTTPS 请求用的 HTTP 代理：启用了的 HTTPS 代理优先，其次 HTTP 代理；
// 返回规整后的 host:port，没有可用项时返回空串。SOCKS 与 PAC 不可用。暴露出来供测试。
std::string PickHttpsProxyFromSystemSettings(const msime::mac::SystemProxySettings &settings);

// 当前生效的系统静态代理（host:port），没有时为空串。
std::string SystemStaticProxy();

} // namespace NetworkProxy
