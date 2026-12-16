#pragma once

#include <string>
#include <vector>

// 系统字体族（CoreText）。对应参考实现 ime_config_fonts.cpp 里的 DirectWrite 字体枚举与
// LOGFONT → 字体族名解析。实现在 fonts.mm，线程安全。
namespace msime::mac::fonts
{
// 已安装的全部字体族名（CTFontManagerCopyAvailableFontFamilyNames），去掉以 '.' 开头的系统私有族，
// 按名字排序、去重。返回的是 CoreText 能直接回认的规范族名（"PingFang SC"），不是本地化显示名。
std::vector<std::string> SystemFontFamilies();

// 把配置里写的字体名（族名、本地化族名「苹方-简」、PostScript 名、完整名）解析成规范族名。
// 系统里没有这个字体时原样返回。
std::string ResolveFamilyName(const std::string &name);

// 族名在当前用户首选语言下的本地化显示名（「苹方-简」）；没有本地化名时返回族名本身。
std::string LocalizedFamilyName(const std::string &family);

// 单行文本的排版宽度（含行尾空白），单位 point。对应 IDWriteTextLayout::GetMetrics 的
// widthIncludingTrailingWhitespace。family 为空或系统里没有时用 PingFang SC；缺字按 CoreText 的
// 级联回落。失败返回负数。
double MeasureTextWidth(const std::wstring &text, const std::string &family, double size);
} // namespace msime::mac::fonts
