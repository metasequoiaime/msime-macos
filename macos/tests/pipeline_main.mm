#import <AppKit/AppKit.h>
#include <string_view>

int RunPipeline(bool checkReload);

int main(int argc, char **argv)
{
    const bool checkReload = argc == 2 && std::string_view(argv[1]) == "--check-reload";
    if (!checkReload)
        return RunPipeline(false);
    @autoreleasepool
    {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp finishLaunching];
        return RunPipeline(true);
    }
}
