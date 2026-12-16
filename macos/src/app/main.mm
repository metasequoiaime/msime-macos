// 输入法进程入口：装随包数据、启动进程内 server（ime_service.h）、注册 IMKServer，然后跑 AppKit 主循环。
// 参考实现这是两个进程（宿主里的 TSF DLL + MetasequoiaImeServer.exe），macOS 上合成一个 IMK 进程。
#import <AppKit/AppKit.h>
#import <InputMethodKit/InputMethodKit.h>

#include "app/app_data.h"
#include "ime_service.h"
#include "log/fanylog.h"
#include "settings/settings_launcher.h"
#include <cstdlib>
#include <filesystem>
#include <string_view>

int main(int argc, const char *argv[])
{
    const bool checkBundle = argc == 2 && std::string_view(argv[1]) == "--check-bundle";
    if (checkBundle && (!std::getenv("METASEQUOIA_IME_DATA_DIR") || !std::getenv("METASEQUOIA_IME_CONFIG_DIR")))
        return 2;
    @autoreleasepool
    {
        [NSApplication sharedApplication];
        InitializeSpdLog();
        AppData::InstallBundledAppData();
        const bool dictionaries = AppData::CheckDictionaries();
        NSBundle *bundle = NSBundle.mainBundle;
        if (checkBundle)
        {
            NSString *controller = [bundle objectForInfoDictionaryKey:@"InputMethodServerControllerClass"];
            const auto helper = std::filesystem::path(bundle.bundlePath.fileSystemRepresentation) /
                                "Contents/Helpers/MetasequoiaImeSettings.app";
            std::error_code ec;
            if (!dictionaries || !controller || !NSClassFromString(controller) ||
                !std::filesystem::equivalent(FindSettingsApplicationPath(), helper, ec))
            {
                NSLog(@"MetasequoiaIME: missing dictionaries, IMK controller or bundled settings application");
                return 1;
            }
            ImeServiceOptions options;
            options.headless = true;
            options.background_services = false;
            options.aux_listener = false;
            if (!StartImeService(options))
                return 1;
            StopImeService();
            return 0;
        }
        if (!StartImeService(ImeServiceOptions{}))
        {
            NSLog(@"MetasequoiaIME: failed to start the input service");
            return 1;
        }
        NSString *connection = [bundle objectForInfoDictionaryKey:@"InputMethodConnectionName"];
        static IMKServer *server = nil;
        server = [[IMKServer alloc] initWithName:connection bundleIdentifier:bundle.bundleIdentifier];
        if (server == nil)
        {
            NSLog(@"MetasequoiaIME: IMKServer init failed for connection %@", connection);
        }
        [NSApp run];
        StopImeService();
    }
    return 0;
}
