// 真实应用测试的驱动工具，由 scripts/test-apps.py 调用，不进 ctest。
//
// 按键用 CGEventPostToPid 直接投给指定进程，不经过「当前前台应用」：测试中途焦点被抢走时，
// 按键也不会落进别的窗口。聊天软件在代码里直接拒绝（自动化输入可能触发封号）。
//
//   app_test_driver check                      辅助功能、按键投递、屏幕录制权限
//   app_test_driver source [id]                显示 / 切换当前输入源
//   app_test_driver refresh <bundle id>        重新启用输入法，让正在运行的应用刷新输入源列表
//   app_test_driver front                      前台应用的 pid 与 bundle id
//   app_test_driver activate <pid>             激活应用，2 秒内没有成为前台则失败
//   app_test_driver keys <pid> <按键串> [毫秒]  例：'nihao<space>'、'<ctrl+shift+e>'、'<shift>'
//   app_test_driver text <pid>                 焦点文本框的内容
//   app_test_driver windows <pid>              在屏窗口：编号 层级 x y 宽 高
//   app_test_driver shot <窗口编号> <文件>      截取单个窗口
//   app_test_driver notify <端口名> <消息>      像设置界面那样通知输入法，如 ConfigChanged
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>

#include <map>
#include <string>
#include <unistd.h>
#include <vector>

namespace
{
int Fail(NSString *message)
{
    fprintf(stderr, "%s\n", message.UTF8String);
    return 1;
}

bool IsForbidden(NSString *bundleId)
{
    NSString *value = bundleId.lowercaseString;
    // com.tencent.* 覆盖微信、企业微信、QQ、腾讯会议。
    return [value hasPrefix:@"com.tencent."] || [value containsString:@"wechat"] || [value containsString:@"weixin"];
}

NSRunningApplication *Target(const char *argument)
{
    NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:atoi(argument)];
    if (app == nil || app.terminated)
    {
        Fail(@"目标进程不存在");
        return nil;
    }
    if (IsForbidden(app.bundleIdentifier))
    {
        Fail([NSString stringWithFormat:@"禁止在 %@ 里测试", app.bundleIdentifier]);
        return nil;
    }
    return app;
}

pid_t FrontPid()
{
    // NSWorkspace 的前台应用要靠主循环更新，命令行工具里直接问窗口服务。
    ProcessSerialNumber psn{};
    pid_t pid = 0;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (GetFrontProcess(&psn) == noErr)
        GetProcessPID(&psn, &pid);
#pragma clang diagnostic pop
    return pid;
}

struct Key
{
    CGKeyCode code;
    CGEventFlags flags;
};

const std::map<std::string, CGKeyCode> kNamedKeys = {
    {"space", kVK_Space},     {"enter", kVK_Return},       {"tab", kVK_Tab},           {"esc", kVK_Escape},
    {"backspace", kVK_Delete}, {"delete", kVK_ForwardDelete}, {"left", kVK_LeftArrow},  {"right", kVK_RightArrow},
    {"up", kVK_UpArrow},      {"down", kVK_DownArrow},     {"pageup", kVK_PageUp},     {"pagedown", kVK_PageDown},
    {"home", kVK_Home},       {"end", kVK_End},            {"f6", kVK_F6},             {"f7", kVK_F7},
    {"f8", kVK_F8},           {"f9", kVK_F9},
};

struct Modifier
{
    CGKeyCode code;
    CGEventFlags flags;
};

// 低位是区分左右的设备标志，IMK 收到的真实事件里也有。
const std::map<std::string, Modifier> kModifiers = {
    {"shift", {kVK_Shift, kCGEventFlagMaskShift | 0x2}},
    {"rshift", {kVK_RightShift, kCGEventFlagMaskShift | 0x4}},
    {"ctrl", {kVK_Control, kCGEventFlagMaskControl | 0x1}},
    {"rctrl", {kVK_RightControl, kCGEventFlagMaskControl | 0x2000}},
    {"alt", {kVK_Option, kCGEventFlagMaskAlternate | 0x20}},
    {"cmd", {kVK_Command, kCGEventFlagMaskCommand | 0x8}},
};

// 美式键盘。
bool AsciiKey(char ch, Key &key)
{
    static const std::string plain = "abcdefghijklmnopqrstuvwxyz0123456789-=[]\\;',./`";
    static const CGKeyCode codes[] = {
        kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F, kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I,
        kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L, kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R,
        kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X, kVK_ANSI_Y, kVK_ANSI_Z, kVK_ANSI_0,
        kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9,
        kVK_ANSI_Minus, kVK_ANSI_Equal, kVK_ANSI_LeftBracket, kVK_ANSI_RightBracket, kVK_ANSI_Backslash,
        kVK_ANSI_Semicolon, kVK_ANSI_Quote, kVK_ANSI_Comma, kVK_ANSI_Period, kVK_ANSI_Slash, kVK_ANSI_Grave};
    static const std::string shifted = "ABCDEFGHIJKLMNOPQRSTUVWXYZ)!@#$%^&*(_+{}|:\"<>?~";
    if (ch == ' ')
    {
        key = {kVK_Space, 0};
        return true;
    }
    if (const auto at = plain.find(ch); at != std::string::npos)
    {
        key = {codes[at], 0};
        return true;
    }
    if (const auto at = shifted.find(ch); at != std::string::npos)
    {
        key = {codes[at], kCGEventFlagMaskShift | 0x2};
        return true;
    }
    return false;
}

struct Stroke
{
    std::vector<Modifier> modifiers;
    bool has_key = false;
    Key key{};
};

bool Parse(const std::string &text, std::vector<Stroke> &out)
{
    for (size_t i = 0; i < text.size(); ++i)
    {
        Stroke stroke;
        const size_t close = text[i] == '<' ? text.find('>', i) : std::string::npos;
        if (close == std::string::npos)
        {
            if (!AsciiKey(text[i], stroke.key))
                return false;
            stroke.has_key = true;
            if (stroke.key.flags)
                stroke.modifiers.push_back(kModifiers.at("shift"));
            out.push_back(stroke);
            continue;
        }
        std::string token = text.substr(i + 1, close - i - 1);
        i = close;
        while (!token.empty())
        {
            const size_t plus = token.find('+', 1);
            const std::string part = token.substr(0, plus);
            token = plus == std::string::npos ? "" : token.substr(plus + 1);
            if (const auto modifier = kModifiers.find(part); modifier != kModifiers.end())
            {
                stroke.modifiers.push_back(modifier->second);
                continue;
            }
            if (const auto named = kNamedKeys.find(part); named != kNamedKeys.end())
                stroke.key = {named->second, 0};
            else if (part == "lt" || part == "gt")
            {
                AsciiKey(part == "lt" ? '<' : '>', stroke.key);
                stroke.modifiers.push_back(kModifiers.at("shift"));
            }
            else if (part.size() != 1 || !AsciiKey(part[0], stroke.key))
                return false;
            stroke.has_key = true;
        }
        out.push_back(stroke);
    }
    return true;
}

void Post(pid_t pid, CGEventSourceRef source, CGKeyCode code, bool down, CGEventFlags flags, bool modifier)
{
    CGEventRef event = CGEventCreateKeyboardEvent(source, code, down);
    if (modifier)
        CGEventSetType(event, kCGEventFlagsChanged);
    CGEventSetFlags(event, flags | kCGEventFlagMaskNonCoalesced);
    CGEventPostToPid(pid, event);
    CFRelease(event);
    usleep(4000);
}

int Keys(pid_t pid, const char *text, int interval)
{
    std::vector<Stroke> strokes;
    if (!Parse(text, strokes))
        return Fail(@"按键串里有不认识的键");
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    for (const Stroke &stroke : strokes)
    {
        if (FrontPid() != pid)
        {
            CFRelease(source);
            return Fail(@"目标应用已不在前台，停止按键");
        }
        CGEventFlags flags = 0;
        for (const Modifier &modifier : stroke.modifiers)
            Post(pid, source, modifier.code, true, flags |= modifier.flags, true);
        if (stroke.has_key)
        {
            Post(pid, source, stroke.key.code, true, flags, false);
            Post(pid, source, stroke.key.code, false, flags, false);
        }
        for (auto it = stroke.modifiers.rbegin(); it != stroke.modifiers.rend(); ++it)
            Post(pid, source, it->code, false, flags &= ~it->flags, true);
        usleep(interval * 1000);
    }
    CFRelease(source);
    return 0;
}

int Text(pid_t pid)
{
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    CFTypeRef focused = nullptr, value = nullptr;
    AXError error = AXUIElementCopyAttributeValue(app, kAXFocusedUIElementAttribute, &focused);
    CFRelease(app);
    if (error != kAXErrorSuccess)
        return Fail(@"取不到焦点控件");
    error = AXUIElementCopyAttributeValue((AXUIElementRef)focused, kAXValueAttribute, &value);
    CFRelease(focused);
    if (error != kAXErrorSuccess || CFGetTypeID(value) != CFStringGetTypeID())
        return Fail(@"焦点控件没有文本");
    fputs(((__bridge NSString *)value).UTF8String, stdout);
    CFRelease(value);
    return 0;
}

// 只重新启用原来就启用的项。
int Refresh(NSString *bundleId)
{
    NSDictionary *filter = @{(__bridge id)kTISPropertyBundleID : bundleId};
    NSArray *enabled = CFBridgingRelease(TISCreateInputSourceList((__bridge CFDictionaryRef)filter, false));
    for (id source in enabled)
        TISDisableInputSource((__bridge TISInputSourceRef)source);
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.5, false);
    OSStatus status = noErr;
    // 先启用输入法本身，再启用它的模式。
    for (const bool mode : {false, true})
        for (id source in enabled)
        {
            const auto type = (__bridge CFStringRef)(__bridge id)TISGetInputSourceProperty(
                (__bridge TISInputSourceRef)source, kTISPropertyInputSourceType);
            if (CFEqual(type, kTISTypeKeyboardInputMode) == mode)
                status = TISEnableInputSource((__bridge TISInputSourceRef)source) ?: status;
        }
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.5, false);
    return status == noErr ? 0 : Fail(@"重新启用输入法失败");
}

int Source(const char *wanted)
{
    if (wanted)
    {
        NSDictionary *filter = @{(__bridge NSString *)kTISPropertyInputSourceID : @(wanted)};
        NSArray *list = CFBridgingRelease(TISCreateInputSourceList((__bridge CFDictionaryRef)filter, false));
        if (list.count == 0 || TISSelectInputSource((__bridge TISInputSourceRef)list[0]) != noErr)
            return Fail(@"切换输入源失败，输入源可能没有启用");
        usleep(200000);
    }
    TISInputSourceRef current = TISCopyCurrentKeyboardInputSource();
    printf("%s\n", ((__bridge NSString *)TISGetInputSourceProperty(current, kTISPropertyInputSourceID)).UTF8String);
    CFRelease(current);
    return 0;
}

int Windows(pid_t pid)
{
    NSArray *list = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
    for (NSDictionary *window in list)
    {
        CGRect r;
        if ([window[(id)kCGWindowOwnerPID] intValue] != pid || [window[(id)kCGWindowAlpha] doubleValue] <= 0 ||
            !CGRectMakeWithDictionaryRepresentation((CFDictionaryRef)window[(id)kCGWindowBounds], &r))
            continue;
        printf("%d %d %.0f %.0f %.0f %.0f\n", [window[(id)kCGWindowNumber] intValue],
               [window[(id)kCGWindowLayer] intValue], r.origin.x, r.origin.y, r.size.width, r.size.height);
    }
    return 0;
}
} // namespace

int main(int argc, char **argv)
{
    @autoreleasepool
    {
        const std::string command = argc > 1 ? argv[1] : "";
        if (command == "check")
        {
            printf("accessibility=%d post=%d screen=%d\n", AXIsProcessTrusted(), CGPreflightPostEventAccess(),
                   CGPreflightScreenCaptureAccess());
            return AXIsProcessTrusted() && CGPreflightPostEventAccess() ? 0 : 1;
        }
        if (command == "source")
            return Source(argc > 2 ? argv[2] : nullptr);
        if (command == "refresh" && argc > 2)
            return Refresh(@(argv[2]));
        if (command == "front")
        {
            const pid_t pid = FrontPid();
            NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
            printf("%d %s\n", pid, app.bundleIdentifier.UTF8String ?: "-");
            return 0;
        }
        if (command == "windows" && argc > 2)
            return Windows(atoi(argv[2]));
        if (command == "shot" && argc > 3)
            return execl("/usr/sbin/screencapture", "screencapture", "-x", "-o", "-l", argv[2], argv[3], nullptr);
        if (command == "notify" && argc > 3)
        {
            CFMessagePortRef port = CFMessagePortCreateRemote(nullptr, (__bridge CFStringRef)@(argv[2]));
            if (port == nullptr)
                return Fail(@"输入法没有监听这个端口");
            NSData *data = [@(argv[3]) dataUsingEncoding:NSUTF8StringEncoding];
            const SInt32 status =
                CFMessagePortSendRequest(port, 1, (__bridge CFDataRef)data, 2, 0, nullptr, nullptr);
            CFRelease(port);
            return status == kCFMessagePortSuccess ? 0 : Fail(@"通知没有送达");
        }
        if (argc < 3)
            return Fail(@"用法见 app_test_driver.mm 开头");
        NSRunningApplication *app = Target(argv[2]);
        if (app == nil)
            return 1;
        const pid_t pid = app.processIdentifier;
        if (command == "activate")
        {
            for (int i = 0; i < 20 && FrontPid() != pid; ++i)
            {
                if (i % 5 == 0)
                {
                    AXUIElementRef element = AXUIElementCreateApplication(pid);
                    AXUIElementSetAttributeValue(element, kAXFrontmostAttribute, kCFBooleanTrue);
                    CFRelease(element);
                }
                usleep(100000);
            }
            return FrontPid() == pid ? 0 : Fail(@"应用没有成为前台");
        }
        if (command == "keys" && argc > 3)
            return Keys(pid, argv[3], argc > 4 ? atoi(argv[4]) : 25);
        if (command == "text")
            return Text(pid);
        return Fail(@"不认识的命令");
    }
}
