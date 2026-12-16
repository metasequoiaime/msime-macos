#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// 摘要、HMAC、随机数与 Base64（CommonCrypto / Security.framework）。对应参考实现里的 BCrypt*
// （BCRYPT_SHA256_ALGORITHM、BCRYPT_ALG_HANDLE_HMAC_FLAG、BCryptGenRandom）和 CryptBinaryToString。
// 全部线程安全、无状态。
namespace msime::mac::crypto
{
using Md5Digest = std::array<std::uint8_t, 16>;
using Sha1Digest = std::array<std::uint8_t, 20>;
using Sha256Digest = std::array<std::uint8_t, 32>;

Md5Digest Md5(std::string_view data);
Sha1Digest Sha1(std::string_view data);
Sha256Digest Sha256(std::string_view data);
Sha1Digest HmacSha1(std::string_view key, std::string_view data);
Sha256Digest HmacSha256(std::string_view key, std::string_view data);

// 增量 SHA-256，给大文件分块用。
class Sha256Stream
{
  public:
    Sha256Stream();
    ~Sha256Stream();
    Sha256Stream(const Sha256Stream &) = delete;
    Sha256Stream &operator=(const Sha256Stream &) = delete;
    void Update(const void *data, std::size_t size);
    Sha256Digest Finish();

  private:
    struct State;
    State *state_;
};

// 系统随机数（SecRandomCopyBytes）。失败返回 false。
bool RandomBytes(void *buffer, std::size_t size);

// 小写十六进制。
std::string ToHex(const std::uint8_t *data, std::size_t size);
template <std::size_t N> std::string ToHex(const std::array<std::uint8_t, N> &digest)
{
    return ToHex(digest.data(), digest.size());
}

// 标准 Base64（带 = 填充、不换行）。
std::string Base64Encode(const std::uint8_t *data, std::size_t size);
inline std::string Base64Encode(std::string_view data)
{
    return Base64Encode(reinterpret_cast<const std::uint8_t *>(data.data()), data.size());
}
// 严格解码：字符集外的字符、错误的填充、非规范编码一律返回 nullopt。忽略 \r\n。
std::optional<std::vector<std::uint8_t>> Base64Decode(std::string_view text);

// AES-256-CBC（PKCS#7 填充）。key 必须 32 字节，iv 必须 16 字节。失败返回 nullopt。
std::optional<std::vector<std::uint8_t>> Aes256CbcEncrypt(const std::uint8_t *key, const std::uint8_t *iv,
                                                         const std::uint8_t *data, std::size_t size);
std::optional<std::vector<std::uint8_t>> Aes256CbcDecrypt(const std::uint8_t *key, const std::uint8_t *iv,
                                                         const std::uint8_t *data, std::size_t size);

// 常量时间比较。
bool ConstantTimeEqual(const std::uint8_t *left, const std::uint8_t *right, std::size_t size);
} // namespace msime::mac::crypto
