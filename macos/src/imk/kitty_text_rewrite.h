#pragma once

// kitty 的 NSTextInputClient 忽略 insertText:replacementRange: 的 replacementRange，把传入文本一律当作
// 新输入写进 pty。智能标点的原地改写只能退而求其次：让 pty 侧终端行编辑器先删掉旧字符再补新字符。
// kitty 会把首字符不是 ASCII 控制符的 insertText 原样写入 pty，因此先发一个可打印的空格作「引子」
// （否则首字节是 0x7f 会被 kitty 的 startswith_ascii_control_char 过滤），再用两个 DEL(0x7f) 删掉引子
// 和光标前的一个 ASCII 标点，最后补上替换字符。整个序列只需一次 insertText，不依赖辅助功能授权。
#include <string>

namespace msime::imk
{
inline bool IsKittyBundleIdentifier(const std::string &bundleIdentifier)
{
    return bundleIdentifier == "net.kovidgoyal.kitty";
}

inline std::wstring BuildKittyDeleteRewriteText(wchar_t replacement)
{
    std::wstring text;
    text.reserve(4);
    text.push_back(L' ');    // printable prefix; keeps kitty from dropping the string as control text
    text.push_back(L'\x7f'); // erase the prefix space
    text.push_back(L'\x7f'); // erase the preceding character
    text.push_back(replacement);
    return text;
}
} // namespace msime::imk
