#pragma once

#include <string>
#include <vector>

// 读系统级设置：外观（深浅色）、减弱动态效果、系统代理。实现在 system_settings.mm，任何线程可调。
namespace msime::mac
{
// 系统外观是浅色。对应参考实现读 HKCU\...\Themes\Personalize\AppsUseLightTheme。
// 读的是全局偏好 AppleInterfaceStyle（缺省 = 浅色），不依赖 NSApp，命令行进程也能用。
bool IsSystemAppearanceLight();

// 「辅助功能 → 显示 → 减弱动态效果」没开。对应 SPI_GETCLIENTAREAANIMATION。
bool SystemAnimationsEnabled();

// 系统代理（「网络 → 详细信息 → 代理」），CFNetworkCopySystemProxySettings 的结果。
struct SystemProxySettings
{
    bool http_enabled = false;
    std::string http_host;
    int http_port = 0;
    bool https_enabled = false;
    std::string https_host;
    int https_port = 0;
    bool socks_enabled = false;
    std::string socks_host;
    int socks_port = 0;
    bool pac_enabled = false;
    std::string pac_url;
    bool auto_discovery_enabled = false;
    std::vector<std::string> exceptions; // 「忽略这些主机与域的代理设置」
};

SystemProxySettings ReadSystemProxySettings();
} // namespace msime::mac
