#include "file_dialog.h"

#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace msime::mac
{
std::filesystem::path PromptOpenFile(const std::string &title, const std::vector<std::string> &extensions)
{
    @autoreleasepool
    {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        panel.message = [NSString stringWithUTF8String:title.c_str()] ?: @"";
        if (!extensions.empty())
        {
            NSMutableArray<UTType *> *types = [NSMutableArray array];
            for (const std::string &extension : extensions)
            {
                UTType *type = [UTType typeWithFilenameExtension:[NSString stringWithUTF8String:extension.c_str()]];
                if (type != nil)
                    [types addObject:type];
            }
            if (types.count > 0)
                panel.allowedContentTypes = types;
        }
        if ([panel runModal] != NSModalResponseOK || panel.URL == nil)
            return {};
        const char *path = panel.URL.path.fileSystemRepresentation;
        return path ? std::filesystem::path(path) : std::filesystem::path();
    }
}
} // namespace msime::mac
