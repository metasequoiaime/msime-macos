#include "utils/dr_dict_lookup.h"

#include "utils/dr_dict_lookup_policy.h"
#include "platform/mac/screen_coords.h"
#include "platform/mac/string_convert.h"
#include "platform/mac/workspace.h"

#include <CoreFoundation/CoreFoundation.h>

#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace DrDictLookup
{
namespace
{
constexpr char kLookupPortName[] = "com.yldm.drdict.lookup";
constexpr char kDrDictBundleId[] = "com.yldm.drdict";

bool SendLookup(const std::string &payload)
{
    CFStringRef port_name = CFStringCreateWithCString(kCFAllocatorDefault, kLookupPortName, kCFStringEncodingUTF8);
    if (!port_name)
        return false;
    CFMessagePortRef remote = CFMessagePortCreateRemote(kCFAllocatorDefault, port_name);
    CFRelease(port_name);
    if (!remote)
        return false;
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(payload.data()),
                                  static_cast<CFIndex>(payload.size()));
    if (!data)
    {
        CFMessagePortInvalidate(remote);
        CFRelease(remote);
        return false;
    }
    const SInt32 status = CFMessagePortSendRequest(remote, static_cast<SInt32>(kLookupRequest), data, 3.0, 3.0,
                                                   nullptr, nullptr);
    CFRelease(data);
    CFMessagePortInvalidate(remote);
    CFRelease(remote);
    return status == kCFMessagePortSuccess;
}

void LaunchLookup(const std::wstring &word, const Placement &placement)
{
    const std::string app = msime::mac::workspace::ApplicationPathForBundleId(kDrDictBundleId);
    if (app.empty())
        return;
    std::vector<std::string> arguments;
    arguments.emplace_back("--lookup");
    arguments.push_back(msime::text::WideToUtf8(word));
    if (placement.caret)
    {
        const CaretRect &c = *placement.caret;
        arguments.emplace_back("--caret");
        arguments.push_back(std::to_string(c.left) + "," + std::to_string(c.top) + "," + std::to_string(c.right) +
                            "," + std::to_string(c.bottom));
    }
    if (placement.keyboard)
        arguments.emplace_back("--keyboard");
    (void)msime::mac::workspace::LaunchApplication(app, arguments, true);
}

void Lookup(const std::wstring &word, const Placement &placement)
{
    const std::string payload = BuildCopyDataPayload(word, placement);
    if (SendLookup(payload))
        return;
    // 已经在运行、只是端口还没开（正在启动）时，再次「启动」不会把参数交给它，所以等端口开了再发。
    if (!msime::mac::workspace::RunningApplicationPids(kDrDictBundleId).empty())
    {
        for (int attempt = 0; attempt < 50; ++attempt)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (SendLookup(payload))
                return;
        }
    }
    LaunchLookup(word, placement);
}

void LookupAsync(std::wstring word, Placement placement)
{
    word = NormalizeWord(word);
    if (word.empty())
        return;
    try
    {
        std::thread([word = std::move(word), placement = std::move(placement)]() { Lookup(word, placement); }).detach();
    }
    catch (...)
    {
        // 起不了线程就放弃这一次查询，不能让异常落到窗口过程或按键工作线程里。
    }
}
} // namespace

void LookupAtPointer(std::wstring word, POINT at)
{
    Placement placement;
    placement.x = at.x;
    placement.y = at.y;
    LookupAsync(std::move(word), std::move(placement));
}

void LookupFromKeyboard(std::wstring word, std::optional<RECT> caret)
{
    Placement placement;
    placement.keyboard = true;
    if (caret)
    {
        placement.caret = CaretRect{caret->left, caret->top, caret->right, caret->bottom};
        placement.x = caret->left;
        placement.y = caret->bottom;
    }
    else
    {
        double x = 0.0;
        double y = 0.0;
        if (msime::mac::CursorPosition(x, y))
        {
            placement.x = static_cast<long>(x);
            placement.y = static_cast<long>(y);
        }
    }
    LookupAsync(std::move(word), std::move(placement));
}
} // namespace DrDictLookup
