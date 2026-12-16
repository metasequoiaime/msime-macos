#include "fonts.h"

#include "string_convert.h"

#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <set>

namespace msime::mac::fonts
{
namespace
{
std::string ToUtf8(CFStringRef text)
{
    if (text == nullptr)
        return {};
    const char *utf8 = [(__bridge NSString *)text UTF8String];
    return utf8 ? std::string(utf8) : std::string();
}

NSString *ToNS(const std::string &text)
{
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding] ?: @"";
}

bool SameName(CFStringRef left, NSString *right)
{
    return left != nullptr && [(__bridge NSString *)left caseInsensitiveCompare:right] == NSOrderedSame;
}
} // namespace

std::vector<std::string> SystemFontFamilies()
{
    std::set<std::string> families;
    @autoreleasepool
    {
        CFArrayRef names = CTFontManagerCopyAvailableFontFamilyNames();
        if (names != nullptr)
        {
            for (NSString *name in (__bridge NSArray *)names)
            {
                if (name.length == 0 || [name hasPrefix:@"."])
                    continue;
                const char *utf8 = name.UTF8String;
                if (utf8 != nullptr)
                    families.insert(utf8);
            }
            CFRelease(names);
        }
    }
    return {families.begin(), families.end()};
}

std::string ResolveFamilyName(const std::string &name)
{
    if (name.empty())
        return name;
    @autoreleasepool
    {
        NSString *requested = ToNS(name);
        // 先按族名精确匹配（含本地化族名）：描述符匹配不到时返回空数组，不会像 CTFontCreateWithName
        // 那样悄悄退回 Helvetica。
        NSDictionary *attributes = @{(__bridge NSString *)kCTFontFamilyNameAttribute : requested};
        CTFontDescriptorRef descriptor = CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)attributes);
        NSSet *mandatory = [NSSet setWithObject:(__bridge NSString *)kCTFontFamilyNameAttribute];
        CFArrayRef matches =
            CTFontDescriptorCreateMatchingFontDescriptors(descriptor, (__bridge CFSetRef)mandatory);
        CFRelease(descriptor);
        if (matches != nullptr)
        {
            std::string family;
            if (CFArrayGetCount(matches) > 0)
            {
                auto match = static_cast<CTFontDescriptorRef>(CFArrayGetValueAtIndex(matches, 0));
                CFStringRef value =
                    static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(match, kCTFontFamilyNameAttribute));
                family = ToUtf8(value);
                if (value)
                    CFRelease(value);
            }
            CFRelease(matches);
            if (!family.empty())
                return family;
        }

        // 再按 PostScript 名 / 完整名：CTFontCreateWithName 总会返回一个字体，要核对名字真的对上。
        CTFontRef font = CTFontCreateWithName((__bridge CFStringRef)requested, 12.0, nullptr);
        if (font == nullptr)
            return name;
        CFStringRef postscript = CTFontCopyPostScriptName(font);
        CFStringRef full = CTFontCopyFullName(font);
        CFStringRef family = CTFontCopyFamilyName(font);
        const bool matched = SameName(postscript, requested) || SameName(full, requested) || SameName(family, requested);
        std::string result = matched ? ToUtf8(family) : name;
        for (CFStringRef value : {postscript, full, family})
        {
            if (value)
                CFRelease(value);
        }
        CFRelease(font);
        return result.empty() ? name : result;
    }
}

std::string LocalizedFamilyName(const std::string &family)
{
    if (family.empty())
        return family;
    @autoreleasepool
    {
        NSDictionary *attributes = @{(__bridge NSString *)kCTFontFamilyNameAttribute : ToNS(family)};
        CTFontDescriptorRef descriptor = CTFontDescriptorCreateWithAttributes((__bridge CFDictionaryRef)attributes);
        CFStringRef localized =
            static_cast<CFStringRef>(CTFontDescriptorCopyLocalizedAttribute(descriptor, kCTFontFamilyNameAttribute, nullptr));
        CFRelease(descriptor);
        std::string result = ToUtf8(localized);
        if (localized)
            CFRelease(localized);
        return result.empty() ? family : result;
    }
}

double MeasureTextWidth(const std::wstring &text, const std::string &family, double size)
{
    if (text.empty())
        return 0.0;
    if (size <= 0.0)
        return -1.0;
    @autoreleasepool
    {
        const std::u16string utf16 = msime::text::WideToUtf16(text);
        CFStringRef string = CFStringCreateWithCharacters(kCFAllocatorDefault,
                                                          reinterpret_cast<const UniChar *>(utf16.data()),
                                                          static_cast<CFIndex>(utf16.size()));
        if (string == nullptr)
            return -1.0;
        const std::string resolved = family.empty() ? std::string("PingFang SC") : ResolveFamilyName(family);
        CTFontRef font = CTFontCreateWithName((__bridge CFStringRef)ToNS(resolved), size, nullptr);
        if (font == nullptr)
        {
            CFRelease(string);
            return -1.0;
        }
        NSDictionary *attributes = @{(__bridge NSString *)kCTFontAttributeName : (__bridge id)font};
        CFAttributedStringRef attributed =
            CFAttributedStringCreate(kCFAllocatorDefault, string, (__bridge CFDictionaryRef)attributes);
        CTLineRef line = attributed ? CTLineCreateWithAttributedString(attributed) : nullptr;
        double width = -1.0;
        if (line != nullptr)
        {
            width = CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr);
            CFRelease(line);
        }
        if (attributed)
            CFRelease(attributed);
        CFRelease(font);
        CFRelease(string);
        return width;
    }
}
} // namespace msime::mac::fonts
