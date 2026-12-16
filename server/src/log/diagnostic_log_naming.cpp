#include "diagnostic_log_naming.h"

#include "platform/mac/app_paths.h"

#include <cwchar>

namespace DiagnosticLogNaming
{
std::wstring DirectoryFor(const std::wstring &data_directory)
{
    return data_directory + L"/logs";
}

std::wstring DefaultDirectory()
{
    const std::filesystem::path directory = msime::mac::UserLogsDirectory();
    return directory.empty() ? std::wstring() : directory.wstring();
}

namespace
{
// 定宽、补零的十进制。
std::wstring Padded(unsigned value, int width)
{
    std::wstring digits = std::to_wstring(value);
    if (static_cast<int>(digits.size()) < width)
        digits.insert(0, static_cast<size_t>(width) - digits.size(), L'0');
    return digits;
}
} // namespace

std::wstring FileNameFor(const wchar_t *channel, const SYSTEMTIME &local_time, unsigned sequence)
{
    // 参考实现用 swprintf_s(L"%s%s-%04u%02u%02u-%02u%02u%02u[-%u].log")。macOS 的 swprintf 在 C locale
    // 下遇到 %ls 里的非 ASCII 字符（前缀是中文）会直接失败，所以按同样的格式手工拼。
    std::wstring name = kFilePrefix;
    name += channel;
    name += L'-';
    name += Padded(local_time.wYear, 4) + Padded(local_time.wMonth, 2) + Padded(local_time.wDay, 2);
    name += L'-';
    name += Padded(local_time.wHour, 2) + Padded(local_time.wMinute, 2) + Padded(local_time.wSecond, 2);
    if (sequence > 1)
        name += L'-' + std::to_wstring(sequence);
    name += L".log";
    return name;
}
} // namespace DiagnosticLogNaming
