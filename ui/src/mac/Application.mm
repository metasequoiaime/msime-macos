// msimeui::Application 在 macOS 上：准备 NSApplication。独立 app（设置、demo）由这里建立普通应用；
// 已经在运行的 NSApplication（输入法进程）里调用时什么都不改。
#include "WinPrelude.h"

#define BOOL MSIME_WIN_BOOL
#include "msimeui/Application.h"

#include "msimeui/apple/AppleRef.h"
#undef BOOL

namespace msimeui
{
bool Application::Initialize()
{
    const bool running = NSApp != nil && NSApp.isRunning;
    [NSApplication sharedApplication];
    if (!running && NSApp.activationPolicy == NSApplicationActivationPolicyProhibited)
    {
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    }
    return SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
}

void Application::Shutdown()
{
    CoUninitialize();
}
} // namespace msimeui
