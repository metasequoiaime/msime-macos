#include "screen_coords.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace msime::mac
{
namespace
{
NSScreen *ScreenForTopLeftPoint(double x, double y)
{
    const double primary_height = PrimaryScreenHeight();
    const NSPoint cocoa = NSMakePoint(x, primary_height - y);
    NSScreen *nearest = nil;
    double best = std::numeric_limits<double>::max();
    for (NSScreen *screen in [NSScreen screens])
    {
        const NSRect frame = screen.frame;
        // 上边界在 Cocoa 坐标里是 maxY；包含判断用半开区间，和 MonitorFromPoint 一致。
        if (cocoa.x >= NSMinX(frame) && cocoa.x < NSMaxX(frame) && cocoa.y > NSMinY(frame) &&
            cocoa.y <= NSMaxY(frame))
            return screen;
        const double dx = std::max({NSMinX(frame) - cocoa.x, 0.0, cocoa.x - NSMaxX(frame)});
        const double dy = std::max({NSMinY(frame) - cocoa.y, 0.0, cocoa.y - NSMaxY(frame)});
        const double distance = dx * dx + dy * dy;
        if (distance < best)
        {
            best = distance;
            nearest = screen;
        }
    }
    return nearest ? nearest : [NSScreen mainScreen];
}

// NSScreen.visibleFrame 每次都同步问 WindowServer，系统忙时一次能到十几毫秒，而候选窗每显示一次要取好几遍。
// 主线程上缓存结果：屏幕参数（含 Dock 大小）、空间、前台 app 变化时立即作废，没有通知的变化最多晚 kWorkAreaLifetime 生效。
constexpr std::chrono::seconds kWorkAreaLifetime{1};

NSMutableDictionary<NSNumber *, NSValue *> *WorkAreaCache()
{
    static NSMutableDictionary<NSNumber *, NSValue *> *cache = [] {
        NSMutableDictionary<NSNumber *, NSValue *> *created = [[NSMutableDictionary alloc] init];
        void (^clear)(NSNotification *) = ^(NSNotification *) {
          [created removeAllObjects];
        };
        [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidChangeScreenParametersNotification
                                                        object:nil
                                                         queue:nil
                                                    usingBlock:clear];
        NSNotificationCenter *workspace = NSWorkspace.sharedWorkspace.notificationCenter;
        for (NSNotificationName name in
             @[ NSWorkspaceActiveSpaceDidChangeNotification, NSWorkspaceDidActivateApplicationNotification ])
            [workspace addObserverForName:name object:nil queue:nil usingBlock:clear];
        return created;
    }();
    return cache;
}

NSRect VisibleFrame(NSScreen *screen)
{
    NSNumber *display = screen.deviceDescription[@"NSScreenNumber"];
    if (!NSThread.isMainThread || !display)
        return screen.visibleFrame;
    static std::chrono::steady_clock::time_point filled;
    NSMutableDictionary<NSNumber *, NSValue *> *cache = WorkAreaCache();
    const auto now = std::chrono::steady_clock::now();
    if (now - filled > kWorkAreaLifetime)
    {
        [cache removeAllObjects];
        filled = now;
    }
    if (NSValue *cached = cache[display])
        return cached.rectValue;
    const NSRect visible = screen.visibleFrame;
    cache[display] = [NSValue valueWithRect:visible];
    return visible;
}
} // namespace

double PrimaryScreenHeight()
{
    NSArray<NSScreen *> *screens = [NSScreen screens];
    if (screens.count == 0)
        return 0;
    return NSMaxY(screens[0].frame);
}

ScreenRect FromCocoaRect(double x, double y, double width, double height)
{
    return {x, PrimaryScreenHeight() - (y + height), width, height};
}

ScreenRect ToCocoaRect(const ScreenRect &rect)
{
    return {rect.x, PrimaryScreenHeight() - (rect.y + rect.height), rect.width, rect.height};
}

ScreenRect WorkAreaForPoint(double x, double y)
{
    NSScreen *screen = ScreenForTopLeftPoint(x, y);
    if (!screen)
        return {};
    const NSRect visible = VisibleFrame(screen);
    return FromCocoaRect(visible.origin.x, visible.origin.y, visible.size.width, visible.size.height);
}

ScreenRect MonitorAreaForPoint(double x, double y)
{
    NSScreen *screen = ScreenForTopLeftPoint(x, y);
    if (!screen)
        return {};
    const NSRect frame = screen.frame;
    return FromCocoaRect(frame.origin.x, frame.origin.y, frame.size.width, frame.size.height);
}

double BackingScaleForPoint(double x, double y)
{
    NSScreen *screen = ScreenForTopLeftPoint(x, y);
    return screen ? screen.backingScaleFactor : 2.0;
}

std::vector<ScreenRect> AllScreenRects(bool work_area)
{
    std::vector<ScreenRect> rects;
    @autoreleasepool
    {
        for (NSScreen *screen in [NSScreen screens])
        {
            const NSRect frame = work_area ? screen.visibleFrame : screen.frame;
            rects.push_back(FromCocoaRect(frame.origin.x, frame.origin.y, frame.size.width, frame.size.height));
        }
    }
    return rects;
}

bool CursorPosition(double &x, double &y)
{
    // CGEvent 的位置本来就是左上原点的全局坐标，不用翻转。
    CGEventRef event = CGEventCreate(nullptr);
    if (event == nullptr)
        return false;
    const CGPoint point = CGEventGetLocation(event);
    CFRelease(event);
    x = point.x;
    y = point.y;
    return true;
}

bool IsFrontmostApplicationFullscreen()
{
    @autoreleasepool
    {
        NSRunningApplication *front = [NSWorkspace sharedWorkspace].frontmostApplication;
        if (front == nil)
            return false;
        const pid_t pid = front.processIdentifier;
        CFArrayRef windows =
            CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
                                       kCGNullWindowID);
        if (windows == nullptr)
            return false;
        const std::vector<ScreenRect> screens = AllScreenRects(false);
        bool fullscreen = false;
        for (NSDictionary *info in (__bridge NSArray *)windows)
        {
            if ([info[(__bridge NSString *)kCGWindowOwnerPID] intValue] != pid ||
                [info[(__bridge NSString *)kCGWindowLayer] intValue] != 0)
                continue;
            CGRect bounds{};
            if (!CGRectMakeWithDictionaryRepresentation(
                    (__bridge CFDictionaryRef)info[(__bridge NSString *)kCGWindowBounds], &bounds))
                continue;
            constexpr double kTolerance = 2.0; // 与参考实现 CoversMonitor 的 1~2px 容差一致
            for (const ScreenRect &screen : screens)
            {
                if (std::abs(bounds.origin.x - screen.x) <= kTolerance &&
                    std::abs(bounds.origin.y - screen.y) <= kTolerance &&
                    std::abs(bounds.size.width - screen.width) <= kTolerance &&
                    std::abs(bounds.size.height - screen.height) <= kTolerance)
                {
                    fullscreen = true;
                    break;
                }
            }
            // 窗口按前后顺序排列：只看这个 app 最前面的普通窗口。
            break;
        }
        CFRelease(windows);
        return fullscreen;
    }
}
} // namespace msime::mac
