#include "common_utils.h"

#include "platform/mac/string_convert.h"

#include <CoreFoundation/CoreFoundation.h>
#include <pwd.h>
#include <unistd.h>

#include <cstdlib>
#include <memory>

using namespace std;

void ShowErrorMessage(HWND /*hWnd*/, const std::wstring &message)
{
    // MessageBox(hWnd, message, L"Error", MB_OK) 的对应物：CFUserNotification 不需要 NSApp，
    // 在任何线程都能弹，并且和 MessageBox 一样阻塞到用户点「好」。
    const std::string utf8 = msime::text::WideToUtf8(message);
    CFStringRef text = CFStringCreateWithBytes(kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(utf8.data()),
                                               static_cast<CFIndex>(utf8.size()), kCFStringEncodingUTF8, false);
    CFOptionFlags response = 0;
    CFUserNotificationDisplayAlert(0, kCFUserNotificationStopAlertLevel, nullptr, nullptr, nullptr, CFSTR("Error"),
                                   text, nullptr, nullptr, nullptr, &response);
    if (text)
        CFRelease(text);
}

// 参考实现用 boost::locale::conv::utf_to_utf；Boost.Locale 是编译库，这里换成同样「非法序列
// 替换、不抛异常」的 platform/mac/string_convert.h。
std::string wstring_to_string(const std::wstring &wstr)
{
    return msime::text::WideToUtf8(wstr);
}

std::wstring string_to_wstring(const std::string &str)
{
    return msime::text::Utf8ToWide(str);
}

namespace CommonUtils
{
string get_local_appdata_path()
{
    return wstring_to_string(get_local_appdata_path_w());
}

string get_ime_data_path()
{
    return wstring_to_string(get_ime_data_path_w());
}

string get_username()
{
    // 参考实现读 USERNAME 环境变量；macOS 上对应的是 USER，取不到时问 getpwuid。
    if (const char *user = std::getenv("USER"); user != nullptr && user[0] != '\0')
        return std::string(user);
    if (const passwd *entry = getpwuid(getuid()); entry != nullptr && entry->pw_name != nullptr)
        return std::string(entry->pw_name);
    return "";
}

std::vector<std::wstring> cvt_str_to_vector(std::wstring text)
{
    std::vector<std::wstring> lines;
    size_t start = 0;
    size_t end = text.find(L',');
    while (end != std::wstring::npos)
    {
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
        end = text.find(L',', start);
    }
    lines.push_back(text.substr(start));
    return lines;
}
} // namespace CommonUtils
