// winshim 的 BOOL 是 int，objc 的是 bool：Win32 名字的头包在 BOOL 改名里，再 #import AppKit
// （同 ui/src/mac/WinPrelude.h）。
#define BOOL MSIME_WIN_BOOL
#include <windows.h>
#include "settings/mac/settings_dialogs_mac.h"
#include "msimeui/mac/HostWindow.h"
#undef BOOL

#include "platform/mac/workspace.h"

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <algorithm>
#include <cmath>

namespace
{
NSString *ToNSString(const std::wstring &text)
{
    NSString *string = [[NSString alloc] initWithBytes:text.data()
                                                length:text.size() * sizeof(wchar_t)
                                              encoding:NSUTF32LittleEndianStringEncoding];
    return string ?: @"";
}

NSArray<UTType *> *ContentTypes(const std::vector<std::string> &extensions)
{
    NSMutableArray<UTType *> *types = [NSMutableArray array];
    for (const std::string &extension : extensions)
    {
        UTType *type = [UTType typeWithFilenameExtension:[NSString stringWithUTF8String:extension.c_str()]];
        if (type)
            [types addObject:type];
    }
    return types;
}

std::filesystem::path PathOf(NSURL *url)
{
    if (!url || !url.fileURL)
        return {};
    return std::filesystem::path(url.fileSystemRepresentation);
}

// 模态对话框结束后把焦点交还给设置窗口。
void RestoreOwner(HWND owner)
{
    if (!owner)
        return;
    NSWindow *window = (__bridge NSWindow *)msimeui::mac::GetNSWindow(owner);
    [window makeKeyAndOrderFront:nil];
}
} // namespace

namespace settings_mac
{
std::filesystem::path PromptOpenFile(HWND owner, const std::wstring &title, const std::vector<std::string> &extensions)
{
    @autoreleasepool
    {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        if (!title.empty())
            panel.message = ToNSString(title);
        if (!extensions.empty())
            panel.allowedContentTypes = ContentTypes(extensions);
        [NSApp activateIgnoringOtherApps:YES];
        const NSModalResponse response = [panel runModal];
        RestoreOwner(owner);
        return response == NSModalResponseOK ? PathOf(panel.URL) : std::filesystem::path();
    }
}

std::vector<std::filesystem::path> PromptOpenFiles(HWND owner, const std::wstring &title,
                                                   const std::vector<std::string> &extensions)
{
    std::vector<std::filesystem::path> paths;
    @autoreleasepool
    {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = YES;
        if (!title.empty())
            panel.message = ToNSString(title);
        if (!extensions.empty())
            panel.allowedContentTypes = ContentTypes(extensions);
        [NSApp activateIgnoringOtherApps:YES];
        const NSModalResponse response = [panel runModal];
        RestoreOwner(owner);
        if (response == NSModalResponseOK)
        {
            for (NSURL *url in panel.URLs)
            {
                const std::filesystem::path path = PathOf(url);
                if (!path.empty())
                    paths.push_back(path);
            }
        }
    }
    return paths;
}

std::filesystem::path PromptSaveFile(HWND owner, const std::wstring &title, const std::wstring &default_name,
                                     const std::vector<std::string> &extensions)
{
    @autoreleasepool
    {
        NSSavePanel *panel = [NSSavePanel savePanel];
        if (!title.empty())
            panel.message = ToNSString(title);
        if (!default_name.empty())
            panel.nameFieldStringValue = ToNSString(default_name);
        if (!extensions.empty())
            panel.allowedContentTypes = ContentTypes(extensions);
        panel.canCreateDirectories = YES;
        [NSApp activateIgnoringOtherApps:YES];
        const NSModalResponse response = [panel runModal];
        RestoreOwner(owner);
        return response == NSModalResponseOK ? PathOf(panel.URL) : std::filesystem::path();
    }
}

std::filesystem::path PromptFolder(HWND owner, const std::wstring &title)
{
    @autoreleasepool
    {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = NO;
        panel.canChooseDirectories = YES;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        if (!title.empty())
            panel.message = ToNSString(title);
        const NSModalResponse response = [panel runModal];
        RestoreOwner(owner);
        return response == NSModalResponseOK ? PathOf(panel.URL) : std::filesystem::path();
    }
}

bool ShowAlert(HWND owner, const std::wstring &text, const std::wstring &caption, AlertButtons buttons,
               AlertStyle style)
{
    @autoreleasepool
    {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = ToNSString(caption);
        alert.informativeText = ToNSString(text);
        alert.alertStyle = style == AlertStyle::Info ? NSAlertStyleInformational
                           : style == AlertStyle::Warning ? NSAlertStyleWarning
                                                          : NSAlertStyleCritical;
        switch (buttons)
        {
        case AlertButtons::Ok:
            [alert addButtonWithTitle:@"确定"];
            break;
        case AlertButtons::OkCancel: {
            NSButton *ok = [alert addButtonWithTitle:@"确定"];
            NSButton *cancel = [alert addButtonWithTitle:@"取消"];
            // MB_DEFBUTTON2：回车落在「取消」上。
            ok.keyEquivalent = @"";
            cancel.keyEquivalent = @"\r";
            break;
        }
        case AlertButtons::YesNo:
            [alert addButtonWithTitle:@"是"];
            [alert addButtonWithTitle:@"否"];
            break;
        }
        [NSApp activateIgnoringOtherApps:YES];
        const NSModalResponse response = [alert runModal];
        RestoreOwner(owner);
        return response == NSAlertFirstButtonReturn;
    }
}

bool OpenPath(const std::filesystem::path &path)
{
    return msime::mac::workspace::OpenFile(path.string());
}

bool OpenUrl(const std::wstring &url)
{
    std::string utf8;
    @autoreleasepool
    {
        utf8 = ToNSString(url).UTF8String ?: "";
    }
    return msime::mac::workspace::OpenUrl(utf8);
}
} // namespace settings_mac
