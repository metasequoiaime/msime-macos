#include "input_source.h"

#include "app_paths.h"

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>

namespace msime::mac::input_source
{
namespace
{
std::string ToUtf8(CFTypeRef value)
{
    if (value == nullptr || CFGetTypeID(value) != CFStringGetTypeID())
        return {};
    NSString *text = (__bridge NSString *)value;
    const char *utf8 = text.UTF8String;
    return utf8 ? std::string(utf8) : std::string();
}

bool BoolProperty(TISInputSourceRef source, CFStringRef key)
{
    CFTypeRef value = TISGetInputSourceProperty(source, key);
    return value != nullptr && CFGetTypeID(value) == CFBooleanGetTypeID() &&
           CFBooleanGetValue(static_cast<CFBooleanRef>(value));
}

NSArray *CopySources(const std::string &bundle_id)
{
    NSDictionary *filter = @{(__bridge NSString *)kTISPropertyBundleID : [NSString stringWithUTF8String:bundle_id.c_str()]};
    CFArrayRef list = TISCreateInputSourceList((__bridge CFDictionaryRef)filter, true);
    return list ? (__bridge_transfer NSArray *)list : @[];
}

SourceInfo Describe(TISInputSourceRef source)
{
    SourceInfo info;
    info.id = ToUtf8(TISGetInputSourceProperty(source, kTISPropertyInputSourceID));
    info.bundle_id = ToUtf8(TISGetInputSourceProperty(source, kTISPropertyBundleID));
    info.localized_name = ToUtf8(TISGetInputSourceProperty(source, kTISPropertyLocalizedName));
    auto languages = static_cast<CFArrayRef>(TISGetInputSourceProperty(source, kTISPropertyInputSourceLanguages));
    if (languages && CFArrayGetCount(languages))
        info.language = ToUtf8(CFArrayGetValueAtIndex(languages, 0));
    info.enabled = BoolProperty(source, kTISPropertyInputSourceIsEnabled);
    info.selected = BoolProperty(source, kTISPropertyInputSourceIsSelected);
    info.select_capable = BoolProperty(source, kTISPropertyInputSourceIsSelectCapable);
    info.enable_capable = BoolProperty(source, kTISPropertyInputSourceIsEnableCapable);
    CFTypeRef type = TISGetInputSourceProperty(source, kTISPropertyInputSourceType);
    info.is_input_mode = type != nullptr && CFGetTypeID(type) == CFStringGetTypeID() &&
                         CFStringCompare(static_cast<CFStringRef>(type), kTISTypeKeyboardInputMode, 0) ==
                             kCFCompareEqualTo;
    return info;
}
} // namespace

std::string DefaultInstalledBundlePath()
{
    return (HomeDirectory() / "Library" / "Input Methods" / "msime-macos.app").string();
}

std::vector<SourceInfo> SourcesForBundle(const std::string &bundle_id)
{
    std::vector<SourceInfo> result;
    @autoreleasepool
    {
        for (id item in CopySources(bundle_id))
            result.push_back(Describe((__bridge TISInputSourceRef)item));
    }
    return result;
}

bool RegisterBundle(const std::string &bundle_path)
{
    @autoreleasepool
    {
        const std::string path = bundle_path.empty() ? DefaultInstalledBundlePath() : bundle_path;
        NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()] isDirectory:YES];
        if (url == nil)
            return false;
        return TISRegisterInputSource((__bridge CFURLRef)url) == noErr;
    }
}

bool EnableAll(const std::string &bundle_id)
{
    bool all_enabled = true;
    bool any = false;
    @autoreleasepool
    {
        for (id item in CopySources(bundle_id))
        {
            auto source = (__bridge TISInputSourceRef)item;
            const SourceInfo info = Describe(source);
            if (!info.enable_capable)
                continue;
            any = true;
            if (!info.enabled && TISEnableInputSource(source) != noErr)
                all_enabled = false;
        }
    }
    return any && all_enabled;
}

bool SelectPrimary(const std::string &bundle_id)
{
    @autoreleasepool
    {
        TISInputSourceRef fallback = nullptr;
        for (id item in CopySources(bundle_id))
        {
            auto source = (__bridge TISInputSourceRef)item;
            const SourceInfo info = Describe(source);
            if (!info.select_capable)
                continue;
            if (info.is_input_mode && info.id == bundle_id + ".Chinese")
                return TISSelectInputSource(source) == noErr;
            if (fallback == nullptr)
                fallback = source;
        }
        return fallback != nullptr && TISSelectInputSource(fallback) == noErr;
    }
}

bool IsCurrentSourceFromBundle(const std::string &bundle_id)
{
    @autoreleasepool
    {
        TISInputSourceRef current = TISCopyCurrentKeyboardInputSource();
        if (current == nullptr)
            return false;
        const std::string id = ToUtf8(TISGetInputSourceProperty(current, kTISPropertyBundleID));
        CFRelease(current);
        return id == bundle_id;
    }
}

void OpenKeyboardSettings()
{
    @autoreleasepool
    {
        // macOS 13 起是「系统设置」的扩展页；旧的 preference pane URL 在新系统上也能落到键盘页。
        NSURL *url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.Keyboard-Settings.extension"];
        if (![[NSWorkspace sharedWorkspace] openURL:url])
            [[NSWorkspace sharedWorkspace]
                openURL:[NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.keyboard"]];
    }
}
} // namespace msime::mac::input_source
