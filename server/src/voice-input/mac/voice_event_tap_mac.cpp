#include "voice_platform_mac.h"
#include "voice-input/voice_input_service.h"

#include <ApplicationServices/ApplicationServices.h>

// Optional global keyboard path (≈ the reference's WH_KEYBOARD_LL hook). A session event tap
// that may swallow events needs Accessibility trust; it is only installed when the process is
// already trusted, so the IME never prompts for it. All functions run on the main thread; the
// tap's run-loop source is attached to the main run loop.
namespace VoiceInput::Platform
{
namespace
{
CFMachPortRef g_tap = nullptr;
CFRunLoopSourceRef g_source = nullptr;
KeyTapHandler g_handler;

// 长按才触发，几十毫秒的误差感觉不到；给出容差，系统可以把它和别的定时器合并唤醒。
constexpr CFTimeInterval kRightOptionPollInterval = 0.025;
constexpr CFTimeInterval kRightOptionPollTolerance = 0.010;
constexpr std::uint64_t kDeviceRightOption = 0x40; // NX_DEVICERALTKEYMASK
CFRunLoopTimerRef g_rightOptionPollTimer = nullptr;
RightOptionPollHandler g_rightOptionPollHandler;
bool g_lastRightOptionDown = false;

void RightOptionPollCallback(CFRunLoopTimerRef, void *)
{
    if (!g_rightOptionPollHandler)
        return;
    const auto flags = static_cast<std::uint64_t>(
        CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState));
    const bool down = (flags & kDeviceRightOption) != 0;
    if (down == g_lastRightOptionDown)
        return;
    g_lastRightOptionDown = down;
    // Copy before invoking: the callback may reinstall or remove the poll.
    const auto handler = g_rightOptionPollHandler;
    handler(down);
}

CGEventRef TapCallback(CGEventTapProxy, CGEventType type, CGEventRef event, void *)
{
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput)
    {
        if (g_tap)
            CGEventTapEnable(g_tap, true);
        return event;
    }
    if (!g_handler || CGEventGetIntegerValueField(event, kCGEventSourceUserData) == kSyntheticEventTag)
        return event;
    int kind = 0;
    switch (type)
    {
    case kCGEventFlagsChanged:
        kind = 0;
        break;
    case kCGEventKeyDown:
        kind = 1;
        break;
    case kCGEventKeyUp:
        kind = 2;
        break;
    default:
        return event;
    }
    const auto key_code = static_cast<std::uint16_t>(CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode));
    const auto flags = static_cast<std::uint64_t>(CGEventGetFlags(event));
    const bool repeat = CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat) != 0;
    return g_handler(kind, key_code, flags, repeat) ? nullptr : event;
}
} // namespace

bool InstallGlobalKeyTap(KeyTapHandler handler)
{
    RemoveGlobalKeyTap();
    if (!AXIsProcessTrusted())
        return false;
    const CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp) |
                             CGEventMaskBit(kCGEventFlagsChanged);
    g_tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, TapCallback,
                             nullptr);
    if (!g_tap)
        return false;
    g_source = CFMachPortCreateRunLoopSource(nullptr, g_tap, 0);
    if (!g_source)
    {
        CFRelease(g_tap);
        g_tap = nullptr;
        return false;
    }
    g_handler = std::move(handler);
    CFRunLoopAddSource(CFRunLoopGetMain(), g_source, kCFRunLoopCommonModes);
    CGEventTapEnable(g_tap, true);
    return true;
}

void RemoveGlobalKeyTap()
{
    if (g_tap)
        CGEventTapEnable(g_tap, false);
    if (g_source)
    {
        CFRunLoopRemoveSource(CFRunLoopGetMain(), g_source, kCFRunLoopCommonModes);
        CFRelease(g_source);
        g_source = nullptr;
    }
    if (g_tap)
    {
        CFMachPortInvalidate(g_tap);
        CFRelease(g_tap);
        g_tap = nullptr;
    }
    g_handler = {};
}

bool IsGlobalKeyTapInstalled()
{
    return g_tap != nullptr;
}

bool InstallRightOptionPoll(RightOptionPollHandler handler)
{
    RemoveRightOptionPoll();
    if (!handler)
        return false;
    const auto flags = static_cast<std::uint64_t>(
        CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState));
    g_lastRightOptionDown = (flags & kDeviceRightOption) != 0;
    g_rightOptionPollHandler = std::move(handler);
    CFRunLoopTimerContext context = {};
    g_rightOptionPollTimer = CFRunLoopTimerCreate(kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + kRightOptionPollInterval,
                                                  kRightOptionPollInterval, 0, 0, RightOptionPollCallback, &context);
    if (!g_rightOptionPollTimer)
    {
        g_rightOptionPollHandler = {};
        return false;
    }
    CFRunLoopTimerSetTolerance(g_rightOptionPollTimer, kRightOptionPollTolerance);
    CFRunLoopAddTimer(CFRunLoopGetMain(), g_rightOptionPollTimer, kCFRunLoopCommonModes);
    return true;
}

void RemoveRightOptionPoll()
{
    if (g_rightOptionPollTimer)
    {
        CFRunLoopTimerInvalidate(g_rightOptionPollTimer);
        CFRunLoopRemoveTimer(CFRunLoopGetMain(), g_rightOptionPollTimer, kCFRunLoopCommonModes);
        CFRelease(g_rightOptionPollTimer);
        g_rightOptionPollTimer = nullptr;
    }
    g_rightOptionPollHandler = {};
}
} // namespace VoiceInput::Platform
