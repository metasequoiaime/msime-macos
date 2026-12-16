#include "system_settings.h"

#import <AppKit/AppKit.h>
#import <CFNetwork/CFNetwork.h>
#import <Foundation/Foundation.h>

namespace msime::mac
{
namespace
{
std::string StringValue(NSDictionary *dict, CFStringRef key)
{
    id value = dict[(__bridge NSString *)key];
    if (![value isKindOfClass:[NSString class]])
        return {};
    const char *utf8 = [(NSString *)value UTF8String];
    return utf8 ? std::string(utf8) : std::string();
}

int IntValue(NSDictionary *dict, CFStringRef key)
{
    id value = dict[(__bridge NSString *)key];
    if (![value isKindOfClass:[NSNumber class]])
        return 0;
    return [(NSNumber *)value intValue];
}
} // namespace

bool IsSystemAppearanceLight()
{
    @autoreleasepool
    {
        CFPropertyListRef value =
            CFPreferencesCopyValue(CFSTR("AppleInterfaceStyle"), kCFPreferencesAnyApplication, kCFPreferencesCurrentUser,
                                   kCFPreferencesAnyHost);
        if (value == nullptr)
            return true;
        bool light = true;
        if (CFGetTypeID(value) == CFStringGetTypeID())
            light = CFStringCompare(static_cast<CFStringRef>(value), CFSTR("Dark"), kCFCompareCaseInsensitive) !=
                    kCFCompareEqualTo;
        CFRelease(value);
        return light;
    }
}

bool SystemAnimationsEnabled()
{
    @autoreleasepool
    {
        return ![[NSWorkspace sharedWorkspace] accessibilityDisplayShouldReduceMotion];
    }
}

SystemProxySettings ReadSystemProxySettings()
{
    SystemProxySettings settings;
    @autoreleasepool
    {
        CFDictionaryRef raw = CFNetworkCopySystemProxySettings();
        if (raw == nullptr)
            return settings;
        NSDictionary *dict = (__bridge_transfer NSDictionary *)raw;
        settings.http_enabled = IntValue(dict, kCFNetworkProxiesHTTPEnable) != 0;
        settings.http_host = StringValue(dict, kCFNetworkProxiesHTTPProxy);
        settings.http_port = IntValue(dict, kCFNetworkProxiesHTTPPort);
        settings.https_enabled = IntValue(dict, kCFNetworkProxiesHTTPSEnable) != 0;
        settings.https_host = StringValue(dict, kCFNetworkProxiesHTTPSProxy);
        settings.https_port = IntValue(dict, kCFNetworkProxiesHTTPSPort);
        settings.socks_enabled = IntValue(dict, kCFNetworkProxiesSOCKSEnable) != 0;
        settings.socks_host = StringValue(dict, kCFNetworkProxiesSOCKSProxy);
        settings.socks_port = IntValue(dict, kCFNetworkProxiesSOCKSPort);
        settings.pac_enabled = IntValue(dict, kCFNetworkProxiesProxyAutoConfigEnable) != 0;
        settings.pac_url = StringValue(dict, kCFNetworkProxiesProxyAutoConfigURLString);
        settings.auto_discovery_enabled = IntValue(dict, kCFNetworkProxiesProxyAutoDiscoveryEnable) != 0;
        id exceptions = dict[(__bridge NSString *)kCFNetworkProxiesExceptionsList];
        if ([exceptions isKindOfClass:[NSArray class]])
        {
            for (id item in (NSArray *)exceptions)
            {
                if ([item isKindOfClass:[NSString class]] && [(NSString *)item UTF8String])
                    settings.exceptions.emplace_back([(NSString *)item UTF8String]);
            }
        }
    }
    return settings;
}
} // namespace msime::mac
