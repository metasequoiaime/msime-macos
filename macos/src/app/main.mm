// 输入法进程入口：装随包数据、启动进程内 server（ime_service.h）、注册 IMKServer，然后跑 AppKit 主循环。
// 参考实现这是两个进程（宿主里的 TSF DLL + MetasequoiaImeServer.exe），macOS 上合成一个 IMK 进程。
#import <AppKit/AppKit.h>
#import <InputMethodKit/InputMethodKit.h>

#include "app/app_data.h"
#import "imk/input_controller.h"
#include "ime_service.h"
#include "log/fanylog.h"
#include "platform/mac/named_lock.h"
#include "settings/settings_launcher.h"
#include "settings/user_data_backup.h"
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
        // IMK 的后台进程需要显示非激活式候选面板，同时保持 Dock 隐藏。
        if (NSApp.activationPolicy != NSApplicationActivationPolicyAccessory &&
            ![NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory])
        {
            NSLog(@"msime-macos: AppKit could not enable input panels");
            if (checkBundle)
                return 1;
        }
        InitializeSpdLog();
        if (!checkBundle)
        {
            // 设置里导入备份时会先停掉输入法再替换数据库；用户这时按键，系统会立刻把输入法拉起来。
            const msime::mac::NamedMutexLock importing(SettingsUserDataBackup::kImportLockName, 120000);
            if (!importing)
                NSLog(@"msime-macos: a user data import is still running, starting anyway");
        }
        AppData::InstallBundledAppData();
        const bool dictionaries = AppData::CheckDictionaries();
        NSBundle *bundle = NSBundle.mainBundle;
        if (checkBundle)
        {
            NSString *controller = [bundle objectForInfoDictionaryKey:@"InputMethodServerControllerClass"];
            const auto helper = std::filesystem::path(bundle.bundlePath.fileSystemRepresentation) /
                                "Contents/Helpers/水杉输入法.app";
            std::error_code ec;
            if (!dictionaries || !controller || !NSClassFromString(controller) ||
                !std::filesystem::equivalent(FindSettingsApplicationPath(), helper, ec))
            {
                NSLog(@"msime-macos: missing dictionaries, IMK controller or bundled settings application");
                return 1;
            }
            ImeServiceOptions options;
            options.headless = true;
            options.background_services = false;
            options.aux_listener = false;
            if (!StartImeService(options))
                return 1;
            NSMenu *menu = [MSInputController inputMenuForTarget:nil];
            NSArray *expected = @[@"悬浮工具栏", @"输入方案", @"表情/符号面板", @"手写识别板",
                                  @"屏幕键盘", @"语音输入", @"设置", @"关于"];
            NSMenu *schemes = [menu itemWithTitle:@"输入方案"].submenu;
            NSUInteger selected = 0;
            for (NSMenuItem *scheme in schemes.itemArray)
                selected += scheme.state == NSControlStateValueOn;
            const auto menuOK = [menu.title isEqualToString:@"水杉"] && [[menu.itemArray valueForKey:@"title"] isEqualToArray:expected] && selected == 1;
            StopImeService();
            if (!menuOK)
                NSLog(@"msime-macos: unexpected IMK menu or input scheme selection");
            return menuOK ? 0 : 1;
        }
        if (!StartImeService(ImeServiceOptions{}))
        {
            NSLog(@"msime-macos: failed to start the input service");
            return 1;
        }
        NSString *connection = [bundle objectForInfoDictionaryKey:@"InputMethodConnectionName"];
        static IMKServer *server = nil;
        server = [[IMKServer alloc] initWithName:connection bundleIdentifier:bundle.bundleIdentifier];
        if (server == nil)
        {
            NSLog(@"msime-macos: IMKServer init failed for connection %@", connection);
        }
        // terminate: 直接 exit，不会从 [NSApp run] 返回；不在这里收尾，录音时静音的系统声音就恢复不了，
        // 还在运行的全局线程也会在静态析构时 std::terminate。StopImeService 可重复调用。
        [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationWillTerminateNotification
                                                        object:nil
                                                         queue:nil
                                                    usingBlock:^(NSNotification *) {
                                                      StopImeService();
                                                    }];
        [NSApp run];
        StopImeService();
    }
    return 0;
}
