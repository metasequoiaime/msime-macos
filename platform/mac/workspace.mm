#include "workspace.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

namespace msime::mac::workspace
{
namespace
{
NSString *ToNS(const std::string &text)
{
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding] ?: @"";
}

std::string FromNS(NSString *text)
{
    const char *utf8 = text.UTF8String;
    return utf8 ? std::string(utf8) : std::string();
}

NSString *const kPayloadKey = @"payload";
} // namespace

bool OpenUrl(const std::string &url)
{
    @autoreleasepool
    {
        NSURL *value = [NSURL URLWithString:ToNS(url)];
        return value != nil && [[NSWorkspace sharedWorkspace] openURL:value];
    }
}

bool OpenFile(const std::string &path)
{
    @autoreleasepool
    {
        NSURL *value = [NSURL fileURLWithPath:ToNS(path)];
        return value != nil && [[NSWorkspace sharedWorkspace] openURL:value];
    }
}

bool RevealInFinder(const std::string &path)
{
    @autoreleasepool
    {
        NSURL *value = [NSURL fileURLWithPath:ToNS(path)];
        if (value == nil)
            return false;
        [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ value ]];
        return true;
    }
}

bool LaunchApplication(const std::string &app_path, const std::vector<std::string> &arguments, bool activate)
{
    @autoreleasepool
    {
        NSURL *url = [NSURL fileURLWithPath:ToNS(app_path) isDirectory:YES];
        if (url == nil || ![[NSFileManager defaultManager] fileExistsAtPath:url.path])
            return false;
        NSWorkspaceOpenConfiguration *configuration = [NSWorkspaceOpenConfiguration configuration];
        NSMutableArray<NSString *> *args = [NSMutableArray array];
        for (const std::string &argument : arguments)
            [args addObject:ToNS(argument)];
        configuration.arguments = args;
        configuration.activates = activate;
        configuration.createsNewApplicationInstance = NO;
        [[NSWorkspace sharedWorkspace] openApplicationAtURL:url
                                              configuration:configuration
                                          completionHandler:^(NSRunningApplication *, NSError *){
                                          }];
        return true;
    }
}

std::vector<int> RunningApplicationPids(const std::string &bundle_id)
{
    std::vector<int> pids;
    @autoreleasepool
    {
        for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:ToNS(bundle_id)])
        {
            if (!app.terminated)
                pids.push_back(app.processIdentifier);
        }
    }
    return pids;
}

bool ActivateRunningApplication(const std::string &bundle_id)
{
    @autoreleasepool
    {
        for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:ToNS(bundle_id)])
        {
            if (!app.terminated)
                return [app activateWithOptions:NSApplicationActivateAllWindows];
        }
        return false;
    }
}

bool TerminateRunningApplications(const std::string &bundle_id)
{
    bool ok = true;
    @autoreleasepool
    {
        for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:ToNS(bundle_id)])
        {
            if (!app.terminated && ![app terminate])
                ok = false;
        }
    }
    return ok;
}

std::string ApplicationPathForBundleId(const std::string &bundle_id)
{
    @autoreleasepool
    {
        NSURL *url = [[NSWorkspace sharedWorkspace] URLForApplicationWithBundleIdentifier:ToNS(bundle_id)];
        return url ? FromNS(url.path) : std::string();
    }
}

void PostDistributedNotification(const std::string &name, const std::string &payload)
{
    @autoreleasepool
    {
        NSDictionary *info = payload.empty() ? nil : @{kPayloadKey : ToNS(payload)};
        [[NSDistributedNotificationCenter defaultCenter] postNotificationName:ToNS(name)
                                                                       object:nil
                                                                     userInfo:info
                                                           deliverImmediately:YES];
    }
}

void *AddDistributedObserver(const std::string &name, std::function<void(const std::string &payload)> handler)
{
    @autoreleasepool
    {
        auto shared = std::make_shared<std::function<void(const std::string &)>>(std::move(handler));
        id token = [[NSDistributedNotificationCenter defaultCenter]
            addObserverForName:ToNS(name)
                        object:nil
                         queue:[NSOperationQueue mainQueue]
                    usingBlock:^(NSNotification *note) {
                      id payload = note.userInfo[kPayloadKey];
                      (*shared)([payload isKindOfClass:[NSString class]] ? FromNS(payload) : std::string());
                    }];
        return (__bridge_retained void *)token;
    }
}

void RemoveDistributedObserver(void *token)
{
    if (token == nullptr)
        return;
    id observer = (__bridge_transfer id)token;
    [[NSDistributedNotificationCenter defaultCenter] removeObserver:observer];
}
} // namespace msime::mac::workspace
