#include "screen_coords.h"

#import <AppKit/AppKit.h>
#include <algorithm>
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
    const NSRect visible = screen.visibleFrame;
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
} // namespace msime::mac
