// 截图核对工具（不随产品发布）：在一个独立的 NSApplication 里按输入法进程同样的方式打开三个面板，
// 等第一帧画完后用 msimeui::mac::SnapshotHostWindow 把窗口内容存成 PNG（不需要屏幕录制权限），然后退出。
//   msime_panels_snapshot.app/Contents/MacOS/msime_panels_snapshot [输出目录，默认 /tmp]
// 环境变量 MSIME_PANELS_SNAPSHOT_KEEP=1 时不退出，留着窗口手动试用。
#define BOOL MSIME_WIN_BOOL
#include <windows.h>
#undef BOOL

#import <AppKit/AppKit.h>
#import <objc/runtime.h>

#define BOOL MSIME_WIN_BOOL
#include "msimeui/mac/HostWindow.h"
#include "panels/panel_host_mac.h"
#include "settings/settings_launcher.h"
#include "voice-input/voice_result_card.h"
#include "voice-input/wave_overlay.h"
#undef BOOL

#include <cstdio>
#include <cstdlib>
#include <string>

int main(int argc, char **argv)
{
    @autoreleasepool
    {
        const std::string outputDirectory = argc > 1 ? argv[1] : "/tmp";
        [NSApplication sharedApplication];
        // 输入法进程是无 Dock 图标的后台 app；照它的样子跑。
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

        // 语音的波形提示条与结果卡片（MSIME_VOICE_OVERLAYS=ON 时是 msimeui 宿主窗口）。
        static WaveOverlay overlay;
        static VoiceResultCard card;
        dispatch_async(dispatch_get_main_queue(), ^{
          overlay.init(nullptr, [](WaveOverlay::Action) {});
          overlay.set_listening(true);
          overlay.set_input_level(0.6f);
          overlay.set_transcript(L"今天天气不错，我们去公园散步吧");
          overlay.show();
          card.init(nullptr);
          card.reset(1);
          std::wstring text;
          for (int i = 1; i <= 40; ++i)
              text += L"第 " + std::to_wstring(i) + L" 句：没有可输入的文本框时，识别结果显示在这张卡片上，可以复制。";
          card.show(1, text);
        });
        // 模拟指针停在卡片正文上，让全文窗口弹出来一起截图。TrackMouseEvent 会核对真实光标位置，所以把
        // 本进程看到的光标位置换成卡片里的点，不移动用户的鼠标。
        dispatch_after(
            dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(0.8 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
              for (NSWindow *window in NSApp.windows)
              {
                  const NSRect frame = window.frame;
                  HWND hwnd = msimeui::mac::HwndFromNSWindow((__bridge void *)window);
                  if (!hwnd || !window.isVisible || frame.size.width != 340 || frame.size.height < 150 ||
                      frame.size.height > 170)
                      continue;
                  const NSPoint cursor = NSMakePoint(NSMinX(frame) + 170, NSMaxY(frame) - 70);
                  method_setImplementation(class_getClassMethod(NSEvent.class, @selector(mouseLocation)),
                                           imp_implementationWithBlock(^NSPoint(id) {
                                             return cursor;
                                           }));
                  SendMessageW(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(170, 70));
              }
            });

        dispatch_async(dispatch_get_main_queue(), ^{
          // 与输入法进程同一条路：settings_launcher 的入口转调注册好的进程内处理函数。
          msime::panels::RegisterInProcessPanels();
          const bool emoji = OpenEmojiPanelApplication();
          const bool handwriting = OpenHandwritingPanelApplication();
          const bool keyboard = OpenKeyboardPanelApplication();
          std::printf("open requested: emoji=%d handwriting=%d keyboard=%d\n", emoji, handwriting, keyboard);
        });

        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(1.5 * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
                         struct Entry
                         {
                             msime::panels::PanelKind kind;
                             const char *name;
                         };
                         const Entry entries[] = {{msime::panels::PanelKind::Emoji, "emoji"},
                                                  {msime::panels::PanelKind::Handwriting, "handwriting"},
                                                  {msime::panels::PanelKind::Keyboard, "keyboard"}};
                         int failures = 0;
                         for (const Entry &entry : entries)
                         {
                             msimeui::Window *window = msime::panels::PanelWindow(entry.kind);
                             const std::string path = outputDirectory + "/msime-panel-" + entry.name + ".png";
                             const bool ok = window && msimeui::mac::SnapshotHostWindow(window->GetHandle(), path.c_str());
                             std::printf("%s: open=%d snapshot=%s\n", entry.name, window != nullptr,
                                         ok ? path.c_str() : "FAILED");
                             if (!ok)
                                 ++failures;
                         }
                         // 其余 msimeui 窗口（语音提示条、结果卡片）。
                         int index = 0;
                         for (NSWindow *window in NSApp.windows)
                         {
                             HWND hwnd = msimeui::mac::HwndFromNSWindow((__bridge void *)window);
                             bool isPanel = false;
                             for (const Entry &entry : entries)
                                 if (msimeui::Window *panel = msime::panels::PanelWindow(entry.kind))
                                     isPanel = isPanel || panel->GetHandle() == hwnd;
                             if (!hwnd || isPanel || !window.isVisible)
                                 continue;
                             const std::string path =
                                 outputDirectory + "/msime-voice-overlay-" + std::to_string(index++) + ".png";
                             const bool ok = msimeui::mac::SnapshotHostWindow(hwnd, path.c_str());
                             std::printf("voice window %.0fx%.0f: snapshot=%s\n", window.frame.size.width,
                                         window.frame.size.height, ok ? path.c_str() : "FAILED");
                         }
                         std::fflush(stdout);
                         if (!std::getenv("MSIME_PANELS_SNAPSHOT_KEEP"))
                         {
                             CloseEmojiPanelApplication();
                             CloseHandwritingPanelApplication();
                             CloseKeyboardPanelApplication();
                             std::exit(failures);
                         }
                       });
        [NSApp run];
    }
    return 0;
}
