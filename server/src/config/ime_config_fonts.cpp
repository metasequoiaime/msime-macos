// 系统字体：用 DirectWrite 枚举字体族（GDI 兜底），并把配置里的字体名解析成 CSS 能匹配的族名。
#include "config/ime_config.h"
#include "platform/mac/fonts.h"
#include "platform/mac/string_convert.h"
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "utils/common_utils.h"

// macOS：参考实现用 DirectWrite 枚举字体族（GDI 兜底），并经 LOGFONT 把配置里的字体名解析成族名。
// 这里换成 CoreText（platform/mac/fonts.h）。返回的是 CoreText 能直接回认的规范族名
// （"PingFang SC"），本地化显示名（「苹方-简」）也能被 ResolveSystemFontFamilyForCss 认回来。

std::string ResolveSystemFontFamilyForCss(const std::string &font)
{
    if (font.empty())
        return font;

    static std::mutex cache_mutex;
    static std::map<std::string, std::string> cache;
    {
        const std::lock_guard<std::mutex> lock(cache_mutex);
        const auto cached = cache.find(font);
        if (cached != cache.end())
            return cached->second;
    }

    const auto remember = [&](std::string value) {
        const std::lock_guard<std::mutex> lock(cache_mutex);
        return cache.emplace(font, std::move(value)).first->second;
    };

    // 参考实现拒绝超过 LF_FACESIZE（32）的名字；同样的上限照搬。
    if (msime::text::Utf8ToUtf16(font).size() >= 32)
        return remember(font);
    return remember(msime::mac::fonts::ResolveFamilyName(font));
}

const std::vector<std::string> &GetSystemFontFamilies()
{
    static std::once_flag once;
    static std::vector<std::string> cached;
    std::call_once(once, [] { cached = msime::mac::fonts::SystemFontFamilies(); });
    return cached;
}
