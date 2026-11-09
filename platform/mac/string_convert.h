#pragma once

#include <cstddef>
#include <string>
#include <string_view>

// UTF-8 / UTF-16 / UTF-32(std::wstring) 之间的转换。macOS 的 wchar_t 是 32 位，std::wstring
// 存完整码点；NSString 是 UTF-16。非法序列一律替换成 U+FFFD，不抛异常。
namespace msime::text
{
std::wstring Utf8ToWide(std::string_view utf8);
std::string WideToUtf8(std::wstring_view wide);
std::u16string WideToUtf16(std::wstring_view wide);
std::wstring Utf16ToWide(std::u16string_view utf16);
std::u16string Utf8ToUtf16(std::string_view utf8);
std::string Utf16ToUtf8(std::u16string_view utf16);
// 码点偏移 ↔ UTF-16 码元偏移（给 NSRange / 光标位置用）。越界时夹到末尾。
std::size_t CodepointOffsetToUtf16(std::wstring_view wide, std::size_t codepoint_offset);
std::size_t Utf16OffsetToCodepoint(std::u16string_view utf16, std::size_t utf16_offset);
} // namespace msime::text
