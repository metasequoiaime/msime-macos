#include "settings/native/native_page_host_mac.h"

#import <AppKit/AppKit.h>

namespace native_settings
{
bool IsHostWindowMiniaturized(void *nsWindow)
{
    NSWindow *window = (__bridge NSWindow *)nsWindow;
    return window && window.miniaturized;
}

bool IsHostWindowForeground(void *nsWindow)
{
    NSWindow *window = (__bridge NSWindow *)nsWindow;
    return window && NSApp.active && window.keyWindow;
}
} // namespace native_settings
