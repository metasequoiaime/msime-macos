#include "string_convert.h"

namespace msime::text
{
namespace
{
constexpr char32_t kReplacement = 0xFFFD;

bool IsValidScalar(char32_t cp)
{
    return cp <= 0x10FFFF && (cp < 0xD800 || cp > 0xDFFF);
}

// 解一个 UTF-8 码点并推进 i。非法或截断的序列吃掉一个字节，返回 U+FFFD。
char32_t DecodeUtf8(std::string_view s, std::size_t &i)
{
    const auto b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80)
    {
        ++i;
        return b0;
    }
    int len = 0;
    char32_t cp = 0;
    char32_t min = 0;
    if ((b0 & 0xE0) == 0xC0)
    {
        len = 2;
        cp = b0 & 0x1F;
        min = 0x80;
    }
    else if ((b0 & 0xF0) == 0xE0)
    {
        len = 3;
        cp = b0 & 0x0F;
        min = 0x800;
    }
    else if ((b0 & 0xF8) == 0xF0)
    {
        len = 4;
        cp = b0 & 0x07;
        min = 0x10000;
    }
    else
    {
        ++i;
        return kReplacement;
    }
    if (i + len > s.size())
    {
        ++i;
        return kReplacement;
    }
    for (int k = 1; k < len; ++k)
    {
        const auto b = static_cast<unsigned char>(s[i + k]);
        if ((b & 0xC0) != 0x80)
        {
            ++i;
            return kReplacement;
        }
        cp = (cp << 6) | (b & 0x3F);
    }
    i += len;
    if (cp < min || !IsValidScalar(cp))
        return kReplacement;
    return cp;
}

void AppendUtf8(std::string &out, char32_t cp)
{
    if (!IsValidScalar(cp))
        cp = kReplacement;
    if (cp < 0x80)
        out.push_back(static_cast<char>(cp));
    else if (cp < 0x800)
    {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else if (cp < 0x10000)
    {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    else
    {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

void AppendUtf16(std::u16string &out, char32_t cp)
{
    if (!IsValidScalar(cp))
        cp = kReplacement;
    if (cp < 0x10000)
        out.push_back(static_cast<char16_t>(cp));
    else
    {
        cp -= 0x10000;
        out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
        out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    }
}

char32_t DecodeUtf16(std::u16string_view s, std::size_t &i)
{
    const char16_t u = s[i++];
    if (u >= 0xD800 && u <= 0xDBFF && i < s.size() && s[i] >= 0xDC00 && s[i] <= 0xDFFF)
        return 0x10000 + ((static_cast<char32_t>(u) - 0xD800) << 10) + (s[i++] - 0xDC00);
    if (u >= 0xD800 && u <= 0xDFFF)
        return kReplacement;
    return u;
}
} // namespace

std::wstring Utf8ToWide(std::string_view utf8)
{
    std::wstring out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size();)
        out.push_back(static_cast<wchar_t>(DecodeUtf8(utf8, i)));
    return out;
}

std::string WideToUtf8(std::wstring_view wide)
{
    std::string out;
    out.reserve(wide.size() * 3);
    for (const wchar_t ch : wide)
        AppendUtf8(out, static_cast<char32_t>(ch));
    return out;
}

std::u16string WideToUtf16(std::wstring_view wide)
{
    std::u16string out;
    out.reserve(wide.size());
    for (const wchar_t ch : wide)
        AppendUtf16(out, static_cast<char32_t>(ch));
    return out;
}

std::wstring Utf16ToWide(std::u16string_view utf16)
{
    std::wstring out;
    out.reserve(utf16.size());
    for (std::size_t i = 0; i < utf16.size();)
        out.push_back(static_cast<wchar_t>(DecodeUtf16(utf16, i)));
    return out;
}

std::u16string Utf8ToUtf16(std::string_view utf8)
{
    std::u16string out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size();)
        AppendUtf16(out, DecodeUtf8(utf8, i));
    return out;
}

std::string Utf16ToUtf8(std::u16string_view utf16)
{
    std::string out;
    out.reserve(utf16.size() * 3);
    for (std::size_t i = 0; i < utf16.size();)
        AppendUtf8(out, DecodeUtf16(utf16, i));
    return out;
}

std::size_t CodepointOffsetToUtf16(std::wstring_view wide, std::size_t codepoint_offset)
{
    std::size_t units = 0;
    const std::size_t end = codepoint_offset < wide.size() ? codepoint_offset : wide.size();
    for (std::size_t i = 0; i < end; ++i)
        units += static_cast<char32_t>(wide[i]) >= 0x10000 ? 2 : 1;
    return units;
}

std::size_t Utf16OffsetToCodepoint(std::u16string_view utf16, std::size_t utf16_offset)
{
    std::size_t count = 0;
    std::size_t i = 0;
    while (i < utf16.size() && i < utf16_offset)
    {
        DecodeUtf16(utf16, i);
        ++count;
    }
    return count;
}
} // namespace msime::text
