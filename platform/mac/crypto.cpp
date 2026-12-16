#include "crypto.h"

#include <CommonCrypto/CommonCryptor.h>
#include <CommonCrypto/CommonDigest.h>
#include <CommonCrypto/CommonHMAC.h>
#include <Security/SecRandom.h>

// CC_MD5 / CC_SHA1 被标成「密码学上不安全」而弃用，但小牛翻译的签名与阿里云的 HMAC-SHA1
// 就是协议规定的算法，不是我们选的。
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace msime::mac::crypto
{
Md5Digest Md5(std::string_view data)
{
    Md5Digest digest{};
    CC_MD5(data.data(), static_cast<CC_LONG>(data.size()), digest.data());
    return digest;
}

Sha1Digest Sha1(std::string_view data)
{
    Sha1Digest digest{};
    CC_SHA1(data.data(), static_cast<CC_LONG>(data.size()), digest.data());
    return digest;
}

Sha256Digest Sha256(std::string_view data)
{
    Sha256Digest digest{};
    CC_SHA256(data.data(), static_cast<CC_LONG>(data.size()), digest.data());
    return digest;
}

Sha1Digest HmacSha1(std::string_view key, std::string_view data)
{
    Sha1Digest digest{};
    CCHmac(kCCHmacAlgSHA1, key.data(), key.size(), data.data(), data.size(), digest.data());
    return digest;
}

Sha256Digest HmacSha256(std::string_view key, std::string_view data)
{
    Sha256Digest digest{};
    CCHmac(kCCHmacAlgSHA256, key.data(), key.size(), data.data(), data.size(), digest.data());
    return digest;
}

struct Sha256Stream::State
{
    CC_SHA256_CTX context;
};

Sha256Stream::Sha256Stream() : state_(new State)
{
    CC_SHA256_Init(&state_->context);
}

Sha256Stream::~Sha256Stream()
{
    delete state_;
}

void Sha256Stream::Update(const void *data, std::size_t size)
{
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    while (size > 0)
    {
        const CC_LONG chunk = static_cast<CC_LONG>(size > (1u << 30) ? (1u << 30) : size);
        CC_SHA256_Update(&state_->context, bytes, chunk);
        bytes += chunk;
        size -= chunk;
    }
}

Sha256Digest Sha256Stream::Finish()
{
    Sha256Digest digest{};
    CC_SHA256_Final(digest.data(), &state_->context);
    return digest;
}

bool RandomBytes(void *buffer, std::size_t size)
{
    return size == 0 || SecRandomCopyBytes(kSecRandomDefault, size, buffer) == errSecSuccess;
}

std::string ToHex(const std::uint8_t *data, std::size_t size)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i)
    {
        hex.push_back(kDigits[data[i] >> 4]);
        hex.push_back(kDigits[data[i] & 0x0F]);
    }
    return hex;
}

namespace
{
constexpr char kBase64Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int Base64Value(char ch)
{
    if (ch >= 'A' && ch <= 'Z')
        return ch - 'A';
    if (ch >= 'a' && ch <= 'z')
        return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9')
        return ch - '0' + 52;
    if (ch == '+')
        return 62;
    if (ch == '/')
        return 63;
    return -1;
}

std::optional<std::vector<std::uint8_t>> RunCryptor(CCOperation operation, const std::uint8_t *key,
                                                   const std::uint8_t *iv, const std::uint8_t *data, std::size_t size)
{
    std::vector<std::uint8_t> out(size + kCCBlockSizeAES128);
    size_t moved = 0;
    const CCCryptorStatus status = CCCrypt(operation, kCCAlgorithmAES, kCCOptionPKCS7Padding, key, kCCKeySizeAES256,
                                           iv, data, size, out.data(), out.size(), &moved);
    if (status != kCCSuccess)
        return std::nullopt;
    out.resize(moved);
    return out;
}
} // namespace

std::string Base64Encode(const std::uint8_t *data, std::size_t size)
{
    std::string out;
    out.reserve((size + 2) / 3 * 4);
    std::size_t i = 0;
    for (; i + 3 <= size; i += 3)
    {
        const std::uint32_t triple = (std::uint32_t{data[i]} << 16) | (std::uint32_t{data[i + 1]} << 8) | data[i + 2];
        out.push_back(kBase64Alphabet[(triple >> 18) & 0x3F]);
        out.push_back(kBase64Alphabet[(triple >> 12) & 0x3F]);
        out.push_back(kBase64Alphabet[(triple >> 6) & 0x3F]);
        out.push_back(kBase64Alphabet[triple & 0x3F]);
    }
    const std::size_t rest = size - i;
    if (rest == 1)
    {
        const std::uint32_t triple = std::uint32_t{data[i]} << 16;
        out.push_back(kBase64Alphabet[(triple >> 18) & 0x3F]);
        out.push_back(kBase64Alphabet[(triple >> 12) & 0x3F]);
        out += "==";
    }
    else if (rest == 2)
    {
        const std::uint32_t triple = (std::uint32_t{data[i]} << 16) | (std::uint32_t{data[i + 1]} << 8);
        out.push_back(kBase64Alphabet[(triple >> 18) & 0x3F]);
        out.push_back(kBase64Alphabet[(triple >> 12) & 0x3F]);
        out.push_back(kBase64Alphabet[(triple >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> Base64Decode(std::string_view text)
{
    std::string clean;
    clean.reserve(text.size());
    for (const char ch : text)
    {
        if (ch == '\r' || ch == '\n')
            continue;
        clean.push_back(ch);
    }
    if (clean.size() % 4 != 0)
        return std::nullopt;
    std::vector<std::uint8_t> out;
    out.reserve(clean.size() / 4 * 3);
    for (std::size_t i = 0; i < clean.size(); i += 4)
    {
        int values[4];
        int padding = 0;
        for (int j = 0; j < 4; ++j)
        {
            const char ch = clean[i + j];
            if (ch == '=')
            {
                // 填充只能出现在最后一组的末尾一两位。
                if (i + 4 != clean.size() || j < 2)
                    return std::nullopt;
                values[j] = 0;
                ++padding;
                continue;
            }
            if (padding > 0)
                return std::nullopt;
            values[j] = Base64Value(ch);
            if (values[j] < 0)
                return std::nullopt;
        }
        const std::uint32_t triple = (static_cast<std::uint32_t>(values[0]) << 18) |
                                     (static_cast<std::uint32_t>(values[1]) << 12) |
                                     (static_cast<std::uint32_t>(values[2]) << 6) | static_cast<std::uint32_t>(values[3]);
        // 非规范编码（填充前那个字符里不用的低位不为零）同样拒收：否则同一段字节有多种写法，
        // 改动这些位的密文能原样通过校验。
        if ((padding == 2 && (triple & 0xFFFF) != 0) || (padding == 1 && (triple & 0xFF) != 0))
            return std::nullopt;
        out.push_back(static_cast<std::uint8_t>((triple >> 16) & 0xFF));
        if (padding < 2)
            out.push_back(static_cast<std::uint8_t>((triple >> 8) & 0xFF));
        if (padding < 1)
            out.push_back(static_cast<std::uint8_t>(triple & 0xFF));
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> Aes256CbcEncrypt(const std::uint8_t *key, const std::uint8_t *iv,
                                                         const std::uint8_t *data, std::size_t size)
{
    return RunCryptor(kCCEncrypt, key, iv, data, size);
}

std::optional<std::vector<std::uint8_t>> Aes256CbcDecrypt(const std::uint8_t *key, const std::uint8_t *iv,
                                                         const std::uint8_t *data, std::size_t size)
{
    return RunCryptor(kCCDecrypt, key, iv, data, size);
}

bool ConstantTimeEqual(const std::uint8_t *left, const std::uint8_t *right, std::size_t size)
{
    std::uint8_t diff = 0;
    for (std::size_t i = 0; i < size; ++i)
        diff |= static_cast<std::uint8_t>(left[i] ^ right[i]);
    return diff == 0;
}
} // namespace msime::mac::crypto
