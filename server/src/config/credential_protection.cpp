#include "config/credential_protection.h"

#include "platform/mac/app_paths.h"
#include "platform/mac/crypto.h"
#include "platform/mac/keychain.h"

#include <cstdlib>
#include <filesystem>
#include <vector>

namespace
{
constexpr std::string_view kPrefix = "keychain:";
// 参考实现的 DPAPI 密文前缀。认得它，才不会把 Windows 上加密过的值当成明文。
constexpr std::string_view kWindowsPrefix = "dpapi:";
// 与参考实现 DPAPI 的 entropy 同一串，这里作为 MAC 的附加数据，把密文绑在「水杉配置凭证 v1」这个用途上。
constexpr char kEntropy[] = "MetasequoiaIME.config.credential.v1";
constexpr char kDefaultService[] = "com.metasequoiaime.credential-protection";
constexpr char kAccount[] = "config.credential.v1";
constexpr std::size_t kKeyBytes = 64; // 前 32 字节加密，后 32 字节 HMAC
constexpr std::size_t kIvBytes = 16;
constexpr std::size_t kTagBytes = 32;

std::string Service()
{
    if (const char *override_service = std::getenv("METASEQUOIA_IME_CREDENTIAL_SERVICE");
        override_service != nullptr && override_service[0] != '\0')
        return override_service;
    return kDefaultService;
}

// 钥匙串项访问控制列表里的另一个 app：输入法进程里放设置 app，设置 app 里放输入法本体，
// 两边读同一把密钥都不弹框。
std::vector<std::string> TrustedApplications()
{
    std::vector<std::string> paths;
    const std::filesystem::path bundle = msime::mac::EnclosingAppBundle();
    if (bundle.empty())
        return paths;
    std::error_code ec;
    // 设置 app 内嵌在输入法 bundle 的 Contents/Helpers 下。
    for (const char *name : {"水杉输入法.app", "MetasequoiaImeSettings.app"})
    {
        const std::filesystem::path embedded = bundle / "Contents" / "Helpers" / name;
        if (std::filesystem::exists(embedded, ec))
        {
            paths.push_back(embedded.string());
            break;
        }
    }
    // 反过来，设置 app 往上两级就是输入法 bundle。
    const std::filesystem::path host = bundle.parent_path().parent_path().parent_path();
    if (host.extension() == ".app" && std::filesystem::exists(host, ec))
        paths.push_back(host.string());
    return paths;
}

std::optional<std::vector<std::uint8_t>> Key()
{
    return msime::mac::keychain::GetOrCreateRandomKey(Service(), kAccount, kKeyBytes, TrustedApplications());
}

std::optional<std::vector<std::uint8_t>> ExistingKey()
{
    auto key = msime::mac::keychain::Read(Service(), kAccount);
    if (!key || key->size() != kKeyBytes)
        return std::nullopt;
    return key;
}

msime::mac::crypto::Sha256Digest Tag(const std::vector<std::uint8_t> &key, const std::uint8_t *data, std::size_t size)
{
    const std::string_view mac_key(reinterpret_cast<const char *>(key.data() + 32), 32);
    std::string message(kEntropy);
    message.append(reinterpret_cast<const char *>(data), size);
    return msime::mac::crypto::HmacSha256(mac_key, message);
}
} // namespace

namespace CredentialProtection
{
bool IsProtected(std::string_view stored)
{
    return stored.substr(0, kPrefix.size()) == kPrefix || stored.substr(0, kWindowsPrefix.size()) == kWindowsPrefix;
}

std::optional<std::string> Protect(const std::string &plaintext)
{
    const auto key = Key();
    if (!key)
        return std::nullopt;
    std::uint8_t iv[kIvBytes];
    if (!msime::mac::crypto::RandomBytes(iv, sizeof(iv)))
        return std::nullopt;
    const auto cipher = msime::mac::crypto::Aes256CbcEncrypt(
        key->data(), iv, reinterpret_cast<const std::uint8_t *>(plaintext.data()), plaintext.size());
    if (!cipher)
        return std::nullopt;
    std::vector<std::uint8_t> blob(iv, iv + kIvBytes);
    blob.insert(blob.end(), cipher->begin(), cipher->end());
    const auto tag = Tag(*key, blob.data(), blob.size());
    blob.insert(blob.end(), tag.begin(), tag.end());
    return std::string(kPrefix) + msime::mac::crypto::Base64Encode(blob.data(), blob.size());
}

std::optional<std::string> Unprotect(const std::string &stored)
{
    if (!IsProtected(stored))
        return stored;
    if (stored.compare(0, kPrefix.size(), kPrefix) != 0)
        return std::nullopt; // DPAPI 密文：只有原来那台 Windows 的那个账户解得开。

    const auto blob = msime::mac::crypto::Base64Decode(std::string_view(stored).substr(kPrefix.size()));
    if (!blob || blob->size() < kIvBytes + 16 + kTagBytes)
        return std::nullopt;
    // 解密只读已有的密钥：没有密钥就是解不开，不为一份无法解开的密文新建一把。
    const auto key = ExistingKey();
    if (!key)
        return std::nullopt;
    const std::size_t body = blob->size() - kTagBytes;
    const auto expected = Tag(*key, blob->data(), body);
    if (!msime::mac::crypto::ConstantTimeEqual(expected.data(), blob->data() + body, kTagBytes))
        return std::nullopt;
    const auto plain =
        msime::mac::crypto::Aes256CbcDecrypt(key->data(), blob->data(), blob->data() + kIvBytes, body - kIvBytes);
    if (!plain)
        return std::nullopt;
    return std::string(reinterpret_cast<const char *>(plain->data()), plain->size());
}
} // namespace CredentialProtection
