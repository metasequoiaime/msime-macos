#pragma once

#include <optional>
#include <string>
#include <string_view>

// config.toml 里的凭证以密文落盘，只有同一个用户账户能解开。
//
// macOS：参考实现用 DPAPI（当前用户范围，前缀 "dpapi:"）。这里用 AES-256-CBC + HMAC-SHA256
// （encrypt-then-MAC），64 字节密钥随机生成后存在登录钥匙串里（通用密码项，service
// "com.metasequoiaime.credential-protection"，account "config.credential.v1"），前缀 "keychain:"。
// 输入法进程与设置 app 共用这把密钥（钥匙串项的访问控制列表里放了两个 app）。
// 从 Windows 拷来的 "dpapi:" 值仍算「已加密」（不会被当成明文发出去），但这里解不开，返回 nullopt。
//
// 测试用 METASEQUOIA_IME_CREDENTIAL_SERVICE 环境变量改 service 名，避免碰用户的真实密钥。
namespace CredentialProtection
{
bool IsProtected(std::string_view stored);

// 返回带 "keychain:" 前缀的密文；钥匙串或加密失败时返回 nullopt。
std::optional<std::string> Protect(const std::string &plaintext);

// 未加密的值（旧版本写下的、用户手工填的）原样返回；密文解不开（配置被拷到别的账户或机器、
// 钥匙串项被删）返回 nullopt。
std::optional<std::string> Unprotect(const std::string &stored);
} // namespace CredentialProtection
