// System headers first: winshim (pulled in by mvi_utils.h) defines Win32 macros that collide
// with CoreServices declarations.
#include <ApplicationServices/ApplicationServices.h>

#include "mvi_utils.h"
#include "voice_target.h"
#include "screen_coords.h"

#include <cmath>

namespace
{
RECT ToRect(const msime::mac::ScreenRect &rect)
{
    RECT result{};
    result.left = static_cast<LONG>(std::lround(rect.x));
    result.top = static_cast<LONG>(std::lround(rect.y));
    result.right = static_cast<LONG>(std::lround(rect.x + rect.width));
    result.bottom = static_cast<LONG>(std::lround(rect.y + rect.height));
    return result;
}

mvi_utils::MonitorMetrics MetricsAtPoint(double x, double y)
{
    mvi_utils::MonitorMetrics metrics{};
    metrics.full = ToRect(msime::mac::MonitorAreaForPoint(x, y));
    metrics.work = ToRect(msime::mac::WorkAreaForPoint(x, y));
    return metrics;
}

// Center of the front-most normal (layer 0) on-screen window owned by `pid`, in CoreGraphics
// global coordinates, which already are the in-process top-left-origin points. Bounds and owner
// pid need no Screen Recording permission (only window names do).
bool FrontWindowCenter(std::int32_t pid, double &x, double &y)
{
    CFArrayRef windows =
        CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID);
    if (!windows)
        return false;
    bool found = false;
    const CFIndex count = CFArrayGetCount(windows);
    for (CFIndex i = 0; i < count && !found; ++i)
    {
        const auto info = static_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(windows, i));
        int owner = 0;
        int layer = -1;
        const auto owner_ref = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowOwnerPID));
        const auto layer_ref = static_cast<CFNumberRef>(CFDictionaryGetValue(info, kCGWindowLayer));
        const auto bounds_ref = static_cast<CFDictionaryRef>(CFDictionaryGetValue(info, kCGWindowBounds));
        if (!owner_ref || !layer_ref || !bounds_ref || !CFNumberGetValue(owner_ref, kCFNumberIntType, &owner) ||
            !CFNumberGetValue(layer_ref, kCFNumberIntType, &layer) || owner != pid || layer != 0)
            continue;
        CGRect bounds{};
        if (!CGRectMakeWithDictionaryRepresentation(bounds_ref, &bounds) || bounds.size.width < 2 ||
            bounds.size.height < 2)
            continue;
        x = CGRectGetMidX(bounds);
        y = CGRectGetMidY(bounds);
        found = true;
    }
    CFRelease(windows);
    return found;
}
} // namespace

mvi_utils::MonitorMetrics mvi_utils::GetForegroundMonitorMetrics()
{
    double x = 0;
    double y = 0;
    const std::int32_t pid = VoiceInput::FocusedClientProcess();
    if (pid <= 0 || !FrontWindowCenter(pid, x, y))
    {
        CGEventRef event = CGEventCreate(nullptr);
        if (event)
        {
            const CGPoint mouse = CGEventGetLocation(event);
            x = mouse.x;
            y = mouse.y;
            CFRelease(event);
        }
    }
    return MetricsAtPoint(x, y);
}

mvi_utils::MonitorMetrics mvi_utils::GetMonitorMetricsForRect(const RECT &rect)
{
    return MetricsAtPoint((static_cast<double>(rect.left) + rect.right) / 2.0,
                          (static_cast<double>(rect.top) + rect.bottom) / 2.0);
}

float mvi_utils::GetForegroundMonitorScale()
{
    return 1.0f;
}
