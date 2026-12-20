#include "voice_platform_mac.h"
#include "voice-input/voice_input_service.h"
#include "string_convert.h"

#import <AppKit/AppKit.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreAudio/CoreAudio.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <vector>

// utils/common_utils.h pulls in the winshim <windows.h>, whose BOOL clashes with Objective-C's;
// .mm files declare the one function they need instead.
namespace CommonUtils
{
std::wstring get_ime_data_path_w();
}

namespace VoiceInput::Platform
{
namespace
{
// Ask once per process for the post-event (Accessibility) permission the first time a
// SendInput/Ctrl+V delivery needs it; the user chose that mode, so the prompt is expected.
bool CanPostEvents()
{
    if (CGPreflightPostEventAccess())
        return true;
    static std::once_flag requested;
    std::call_once(requested, [] { CGRequestPostEventAccess(); });
    return CGPreflightPostEventAccess();
}

CGEventSourceRef EventSource()
{
    // A private state table keeps the posted events from inheriting the user's held modifiers
    // (the user may still be holding Right Option when a short recording commits).
    static CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    return source;
}

bool PostKey(CGKeyCode key, bool down, CGEventFlags flags, const UniChar *chars, UniCharCount count)
{
    CGEventRef event = CGEventCreateKeyboardEvent(EventSource(), key, down);
    if (!event)
        return false;
    CGEventSetFlags(event, flags);
    if (chars && count)
        CGEventKeyboardSetUnicodeString(event, count, chars);
    CGEventSetIntegerValueField(event, kCGEventSourceUserData, kSyntheticEventTag);
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
    return true;
}

struct SavedPasteboard
{
    NSInteger change_count = -1; // our write's change count
    NSArray<NSPasteboardItem *> *items = nil;
};
std::mutex g_pasteboard_mutex;
SavedPasteboard g_saved_pasteboard;
std::atomic<std::uint64_t> g_pasteboard_generation{0};
constexpr double kPasteboardRestoreDelaySeconds = 0.8;

std::wstring ExistingFile(const std::wstring &path)
{
    struct stat info{};
    return !path.empty() && stat(msime::text::WideToUtf8(path).c_str(), &info) == 0 ? path : std::wstring();
}
} // namespace

std::uint32_t PostUnicodeCharacter(wchar_t ch)
{
    if (!CanPostEvents())
        return 0;
    // UTF-32 code point -> one or two UTF-16 units for the event's Unicode string.
    UniChar units[2]{};
    UniCharCount count = 0;
    const auto code = static_cast<std::uint32_t>(ch);
    if (code >= 0x10000 && code <= 0x10FFFF)
    {
        units[0] = static_cast<UniChar>(0xD800 + ((code - 0x10000) >> 10));
        units[1] = static_cast<UniChar>(0xDC00 + ((code - 0x10000) & 0x3FF));
        count = 2;
    }
    else
    {
        units[0] = static_cast<UniChar>(code);
        count = 1;
    }
    std::uint32_t posted = 0;
    // Key code 0 is irrelevant: the receiving text view inserts the Unicode string.
    if (PostKey(0, true, 0, units, count))
        ++posted;
    else
        return posted;
    if (PostKey(0, false, 0, units, count))
        ++posted;
    return posted;
}

bool WriteTextToPasteboard(const std::wstring &text)
{
    if (!CanPostEvents())
        return false; // A paste could not be sent anyway; leave the pasteboard alone.
    @autoreleasepool
    {
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
        // Deep-copy every item and type so the user's clipboard can be put back afterwards.
        NSMutableArray<NSPasteboardItem *> *saved = [NSMutableArray array];
        for (NSPasteboardItem *item in pasteboard.pasteboardItems)
        {
            NSPasteboardItem *copy = [[NSPasteboardItem alloc] init];
            for (NSPasteboardType type in item.types)
            {
                NSData *data = [item dataForType:type];
                if (data)
                    [copy setData:data forType:type];
            }
            [saved addObject:copy];
        }
        const std::u16string utf16 = msime::text::WideToUtf16(text);
        NSString *string = [NSString stringWithCharacters:reinterpret_cast<const unichar *>(utf16.data())
                                                   length:utf16.size()];
        [pasteboard clearContents];
        if (![pasteboard setString:string forType:NSPasteboardTypeString])
        {
            if (saved.count)
                [pasteboard writeObjects:saved];
            return false;
        }
        std::lock_guard<std::mutex> lock(g_pasteboard_mutex);
        // A restore still pending from an earlier paste would put back our own text; the
        // first saved user content wins.
        if (g_saved_pasteboard.items == nil)
            g_saved_pasteboard.items = saved;
        g_saved_pasteboard.change_count = pasteboard.changeCount;
        ++g_pasteboard_generation;
        return true;
    }
}

std::uint32_t PostPasteShortcut()
{
    if (!CanPostEvents())
        return 0;
    std::uint32_t posted = 0;
    if (!PostKey(kVK_Command, true, kCGEventFlagMaskCommand, nullptr, 0))
        return posted;
    ++posted;
    if (!PostKey(kVK_ANSI_V, true, kCGEventFlagMaskCommand, nullptr, 0))
        return posted;
    ++posted;
    if (!PostKey(kVK_ANSI_V, false, kCGEventFlagMaskCommand, nullptr, 0))
        return posted;
    ++posted;
    if (!PostKey(kVK_Command, false, 0, nullptr, 0))
        return posted;
    ++posted;
    return posted;
}

void ReleasePasteShortcutKeys(bool v_key_down, bool command_key_down)
{
    if (v_key_down)
        PostKey(kVK_ANSI_V, false, command_key_down ? kCGEventFlagMaskCommand : 0, nullptr, 0);
    if (command_key_down)
        PostKey(kVK_Command, false, 0, nullptr, 0);
}

void SchedulePasteboardRestore()
{
    const std::uint64_t generation = g_pasteboard_generation.load();
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(kPasteboardRestoreDelaySeconds * NSEC_PER_SEC)),
                   dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                     @autoreleasepool
                     {
                         std::lock_guard<std::mutex> lock(g_pasteboard_mutex);
                         // A newer paste owns the restore.
                         if (generation != g_pasteboard_generation.load() || g_saved_pasteboard.items == nil)
                             return;
                         NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
                         // Only undo our own write: if the user or another app copied something
                         // meanwhile, that newer content stays.
                         if (pasteboard.changeCount == g_saved_pasteboard.change_count)
                         {
                             [pasteboard clearContents];
                             if (g_saved_pasteboard.items.count)
                                 [pasteboard writeObjects:g_saved_pasteboard.items];
                         }
                         g_saved_pasteboard = SavedPasteboard{};
                     }
                   });
}

bool CopyTextToPasteboard(const std::wstring &text)
{
    @autoreleasepool
    {
        const std::u16string utf16 = msime::text::WideToUtf16(text);
        NSString *string = [NSString stringWithCharacters:reinterpret_cast<const unichar *>(utf16.data())
                                                   length:utf16.size()];
        NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
        [pasteboard clearContents];
        return [pasteboard setString:string forType:NSPasteboardTypeString];
    }
}

void ShowNotice(const std::wstring &message, bool error)
{
    @autoreleasepool
    {
        const std::u16string utf16 = msime::text::WideToUtf16(message);
        CFStringRef text = CFStringCreateWithCharacters(nullptr, reinterpret_cast<const UniChar *>(utf16.data()),
                                                        static_cast<CFIndex>(utf16.size()));
        CFStringRef title = CFSTR("水杉");
        // Non-modal, returns immediately; the reference showed MessageBoxW on a helper thread
        // so the control queue never waits for the user.
        CFUserNotificationDisplayNotice(0, error ? kCFUserNotificationStopAlertLevel : kCFUserNotificationNoteAlertLevel,
                                        nullptr, nullptr, nullptr, title, text, nullptr);
        if (text)
            CFRelease(text);
    }
}

Permission MicrophoneAccess()
{
    switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio])
    {
    case AVAuthorizationStatusAuthorized:
        return Permission::Granted;
    case AVAuthorizationStatusNotDetermined:
        return Permission::Undetermined;
    default:
        return Permission::Denied;
    }
}

void RequestMicrophoneAccess()
{
    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio
                             completionHandler:^(BOOL) {
                             }];
}

std::vector<CaptureDeviceInfo> CaptureDevices()
{
    std::vector<CaptureDeviceInfo> result;
    AudioObjectPropertyAddress devices_address{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal,
                                               kAudioObjectPropertyElementMain};
    UInt32 bytes = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &devices_address, 0, nullptr, &bytes) != noErr ||
        bytes == 0 || bytes % sizeof(AudioDeviceID) != 0)
        return result;
    const NSUInteger count = bytes / sizeof(AudioDeviceID);
    std::vector<AudioDeviceID> ids(count);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &devices_address, 0, nullptr, &bytes, ids.data()) != noErr ||
        bytes != count * sizeof(AudioDeviceID))
        return result;
    AudioDeviceID default_id = kAudioObjectUnknown;
    UInt32 default_bytes = sizeof(default_id);
    AudioObjectPropertyAddress default_address{kAudioHardwarePropertyDefaultInputDevice,
                                               kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    (void)AudioObjectGetPropertyData(kAudioObjectSystemObject, &default_address, 0, nullptr, &default_bytes,
                                     &default_id);
    for (AudioDeviceID device : ids)
    {
        AudioObjectPropertyAddress streams_address{kAudioDevicePropertyStreams, kAudioDevicePropertyScopeInput,
                                                   kAudioObjectPropertyElementMain};
        UInt32 stream_bytes = 0;
        if (AudioObjectGetPropertyDataSize(device, &streams_address, 0, nullptr, &stream_bytes) != noErr ||
            stream_bytes < sizeof(AudioStreamID) || stream_bytes % sizeof(AudioStreamID))
            continue;
        AudioObjectPropertyAddress uid_address{kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal,
                                               kAudioObjectPropertyElementMain};
        CFStringRef uid_value = nullptr;
        UInt32 uid_bytes = sizeof(uid_value);
        if (AudioObjectGetPropertyData(device, &uid_address, 0, nullptr, &uid_bytes, &uid_value) != noErr ||
            !uid_value)
            continue;
        std::string uid = [(__bridge NSString *)uid_value UTF8String] ?: "";
        CFRelease(uid_value);
        if (uid.empty())
            continue;
        std::string name;
        AudioObjectPropertyAddress name_address{kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal,
                                                kAudioObjectPropertyElementMain};
        CFStringRef name_value = nullptr;
        UInt32 name_bytes = sizeof(name_value);
        if (AudioObjectGetPropertyData(device, &name_address, 0, nullptr, &name_bytes, &name_value) == noErr &&
            name_value)
        {
            name = [(__bridge NSString *)name_value UTF8String] ?: "";
            CFRelease(name_value);
        }
        if (name.empty())
            name = "未命名录音设备";
        result.push_back(CaptureDeviceInfo{std::move(uid), std::move(name), device == default_id});
    }
    std::sort(result.begin(), result.end(), [](const CaptureDeviceInfo &a, const CaptureDeviceInfo &b) {
        if (a.is_default != b.is_default)
            return a.is_default;
        if (a.name != b.name)
            return a.name < b.name;
        return a.uid < b.uid;
    });
    return result;
}

std::wstring ResolveCuePath(const wchar_t *filename)
{
    const std::wstring name(filename);
    const std::wstring ime_data = CommonUtils::get_ime_data_path_w();
    if (!ime_data.empty())
    {
        const std::wstring installed = ExistingFile(ime_data + L"/assets/audios/" + name);
        if (!installed.empty())
            return installed;
    }
    @autoreleasepool
    {
        NSString *resources = [[NSBundle mainBundle] resourcePath];
        if (resources)
        {
            const std::wstring bundled = ExistingFile(
                msime::text::Utf8ToWide(resources.UTF8String ? resources.UTF8String : "") + L"/assets/audios/" + name);
            if (!bundled.empty())
                return bundled;
        }
        NSString *executable = [[NSBundle mainBundle] executablePath];
        if (executable)
        {
            const std::wstring directory =
                msime::text::Utf8ToWide(executable.stringByDeletingLastPathComponent.UTF8String);
            return directory + L"/assets/audios/" + name;
        }
    }
    return {};
}
} // namespace VoiceInput::Platform
