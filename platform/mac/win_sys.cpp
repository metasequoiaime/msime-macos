// platform/winshim/msime_win_sys.h 的实现。
#define __STDC_WANT_LIB_EXT1__ 1
#include "platform/winshim/msime_win_sys.h"

#include "string_convert.h"

#include <fcntl.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>
#include <sys/time.h>
#include <thread>

namespace
{
thread_local DWORD t_last_error = ERROR_SUCCESS;

DWORD ErrnoToWin32(int error)
{
    switch (error)
    {
    case 0:
        return ERROR_SUCCESS;
    case ENOENT:
        return ERROR_FILE_NOT_FOUND;
    case ENOTDIR:
        return ERROR_PATH_NOT_FOUND;
    case EACCES:
    case EPERM:
    case EROFS:
        return ERROR_ACCESS_DENIED;
    case EEXIST:
        return ERROR_ALREADY_EXISTS;
    case EXDEV:
        return ERROR_NOT_SAME_DEVICE;
    case ENOTEMPTY:
        return ERROR_DIR_NOT_EMPTY;
    case EBUSY:
    case ETXTBSY:
        return ERROR_SHARING_VIOLATION;
    case ENOMEM:
        return ERROR_NOT_ENOUGH_MEMORY;
    default:
        return ERROR_INVALID_PARAMETER;
    }
}

void FillSystemTime(const std::tm &tm, int milliseconds, LPSYSTEMTIME time)
{
    time->wYear = static_cast<WORD>(tm.tm_year + 1900);
    time->wMonth = static_cast<WORD>(tm.tm_mon + 1);
    time->wDayOfWeek = static_cast<WORD>(tm.tm_wday);
    time->wDay = static_cast<WORD>(tm.tm_mday);
    time->wHour = static_cast<WORD>(tm.tm_hour);
    time->wMinute = static_cast<WORD>(tm.tm_min);
    time->wSecond = static_cast<WORD>(tm.tm_sec);
    time->wMilliseconds = static_cast<WORD>(milliseconds);
}

std::string WidePathToUtf8(LPCWSTR path)
{
    return path ? msime::text::WideToUtf8(path) : std::string();
}

bool IsSupportedCodePage(UINT code_page)
{
    return code_page == CP_UTF8 || code_page == CP_ACP || code_page == CP_OEMCP;
}

// 严格的 UTF-8 解码：遇到非法序列返回 false。
bool StrictUtf8Valid(const char *data, size_t size)
{
    size_t i = 0;
    while (i < size)
    {
        const auto b0 = static_cast<unsigned char>(data[i]);
        if (b0 < 0x80)
        {
            ++i;
            continue;
        }
        int len = 0;
        char32_t cp = 0;
        char32_t min = 0;
        if ((b0 & 0xE0) == 0xC0)
        {
            len = 2;
            cp = b0 & 0x1F;
            min = 0x80;
        }
        else if ((b0 & 0xF0) == 0xE0)
        {
            len = 3;
            cp = b0 & 0x0F;
            min = 0x800;
        }
        else if ((b0 & 0xF8) == 0xF0)
        {
            len = 4;
            cp = b0 & 0x07;
            min = 0x10000;
        }
        else
            return false;
        if (i + static_cast<size_t>(len) > size)
            return false;
        for (int k = 1; k < len; ++k)
        {
            const auto b = static_cast<unsigned char>(data[i + k]);
            if ((b & 0xC0) != 0x80)
                return false;
            cp = (cp << 6) | (b & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += static_cast<size_t>(len);
    }
    return true;
}
} // namespace

DWORD GetLastError()
{
    return t_last_error;
}

void SetLastError(DWORD error)
{
    t_last_error = error;
}

void GetLocalTime(LPSYSTEMTIME time)
{
    if (!time)
        return;
    timeval now{};
    gettimeofday(&now, nullptr);
    std::tm tm{};
    const time_t seconds = now.tv_sec;
    localtime_r(&seconds, &tm);
    FillSystemTime(tm, static_cast<int>(now.tv_usec / 1000), time);
}

void GetSystemTime(LPSYSTEMTIME time)
{
    if (!time)
        return;
    timeval now{};
    gettimeofday(&now, nullptr);
    std::tm tm{};
    const time_t seconds = now.tv_sec;
    gmtime_r(&seconds, &tm);
    FillSystemTime(tm, static_cast<int>(now.tv_usec / 1000), time);
}

void GetSystemTimeAsFileTime(LPFILETIME time)
{
    if (!time)
        return;
    // 1601-01-01 到 1970-01-01 之间的 100ns 刻度数。
    constexpr ULONGLONG kEpochDelta = 116444736000000000ull;
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    const ULONGLONG ticks = kEpochDelta + static_cast<ULONGLONG>(now.tv_sec) * 10000000ull +
                            static_cast<ULONGLONG>(now.tv_nsec) / 100ull;
    time->dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFull);
    time->dwHighDateTime = static_cast<DWORD>(ticks >> 32);
}

ULONGLONG GetTickCount64()
{
    // CLOCK_MONOTONIC 在 Darwin 上包含睡眠时间，对应 GetTickCount64 的「自开机起」。
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<ULONGLONG>(now.tv_sec) * 1000ull + static_cast<ULONGLONG>(now.tv_nsec) / 1000000ull;
}

DWORD GetTickCount()
{
    return static_cast<DWORD>(GetTickCount64());
}

void Sleep(DWORD milliseconds)
{
    if (milliseconds == INFINITE)
    {
        for (;;)
            pause();
    }
    if (milliseconds == 0)
    {
        std::this_thread::yield();
        return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

DWORD GetCurrentProcessId()
{
    return static_cast<DWORD>(getpid());
}

DWORD GetCurrentThreadId()
{
    uint64_t id = 0;
    pthread_threadid_np(nullptr, &id);
    return static_cast<DWORD>(id);
}

int MultiByteToWideChar(UINT code_page, DWORD flags, LPCSTR multi_byte, int multi_byte_count, LPWSTR wide,
                        int wide_count)
{
    if (!IsSupportedCodePage(code_page) || multi_byte == nullptr || multi_byte_count == 0 || wide_count < 0 ||
        (wide == nullptr && wide_count != 0))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    const size_t size = multi_byte_count < 0 ? std::strlen(multi_byte) + 1 : static_cast<size_t>(multi_byte_count);
    if ((flags & MB_ERR_INVALID_CHARS) != 0 && !StrictUtf8Valid(multi_byte, size))
    {
        SetLastError(ERROR_NO_UNICODE_TRANSLATION);
        return 0;
    }
    const std::wstring converted = msime::text::Utf8ToWide(std::string_view(multi_byte, size));
    if (wide_count == 0)
        return static_cast<int>(converted.size());
    if (converted.size() > static_cast<size_t>(wide_count))
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    std::wmemcpy(wide, converted.data(), converted.size());
    return static_cast<int>(converted.size());
}

int WideCharToMultiByte(UINT code_page, DWORD flags, LPCWSTR wide, int wide_count, LPSTR multi_byte,
                        int multi_byte_count, LPCSTR, BOOL *used_default_char)
{
    if (!IsSupportedCodePage(code_page) || wide == nullptr || wide_count == 0 || multi_byte_count < 0 ||
        (multi_byte == nullptr && multi_byte_count != 0))
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    if (used_default_char)
        *used_default_char = FALSE;
    const size_t size = wide_count < 0 ? std::wcslen(wide) + 1 : static_cast<size_t>(wide_count);
    if ((flags & WC_ERR_INVALID_CHARS) != 0)
    {
        for (size_t i = 0; i < size; ++i)
        {
            const auto cp = static_cast<char32_t>(wide[i]);
            if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            {
                SetLastError(ERROR_NO_UNICODE_TRANSLATION);
                return 0;
            }
        }
    }
    const std::string converted = msime::text::WideToUtf8(std::wstring_view(wide, size));
    if (multi_byte_count == 0)
        return static_cast<int>(converted.size());
    if (converted.size() > static_cast<size_t>(multi_byte_count))
    {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    std::memcpy(multi_byte, converted.data(), converted.size());
    return static_cast<int>(converted.size());
}

void *SecureZeroMemory(void *destination, SIZE_T length)
{
    if (destination != nullptr && length > 0)
        memset_s(destination, length, 0, length);
    return destination;
}

BOOL MoveFileExW(LPCWSTR existing, LPCWSTR replacement, DWORD flags)
{
    const std::string from = WidePathToUtf8(existing);
    const std::string to = WidePathToUtf8(replacement);
    if (from.empty() || to.empty())
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    struct stat target_stat{};
    if ((flags & MOVEFILE_REPLACE_EXISTING) == 0 && ::lstat(to.c_str(), &target_stat) == 0)
    {
        SetLastError(ERROR_ALREADY_EXISTS);
        return FALSE;
    }
    if ((flags & MOVEFILE_WRITE_THROUGH) != 0)
    {
        const int fd = ::open(from.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd >= 0)
        {
            ::fsync(fd);
            ::close(fd);
        }
    }
    if (::rename(from.c_str(), to.c_str()) == 0)
    {
        SetLastError(ERROR_SUCCESS);
        return TRUE;
    }
    const int rename_error = errno;
    if (rename_error == EXDEV && (flags & MOVEFILE_COPY_ALLOWED) != 0)
    {
        std::error_code ec;
        std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec && std::filesystem::remove(from, ec))
        {
            SetLastError(ERROR_SUCCESS);
            return TRUE;
        }
        SetLastError(ErrnoToWin32(ec.value()));
        return FALSE;
    }
    SetLastError(ErrnoToWin32(rename_error));
    return FALSE;
}

BOOL DeleteFileW(LPCWSTR path)
{
    const std::string target = WidePathToUtf8(path);
    struct stat info{};
    if (target.empty() || ::lstat(target.c_str(), &info) != 0)
    {
        SetLastError(target.empty() ? ERROR_INVALID_PARAMETER : ErrnoToWin32(errno));
        return FALSE;
    }
    if (S_ISDIR(info.st_mode))
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (::unlink(target.c_str()) != 0)
    {
        SetLastError(ErrnoToWin32(errno));
        return FALSE;
    }
    SetLastError(ERROR_SUCCESS);
    return TRUE;
}

BOOL MoveFileExW(const char *existing_utf8, const char *replacement_utf8, DWORD flags)
{
    if (existing_utf8 == nullptr || replacement_utf8 == nullptr)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    const std::wstring from = msime::text::Utf8ToWide(existing_utf8);
    const std::wstring to = msime::text::Utf8ToWide(replacement_utf8);
    return MoveFileExW(from.c_str(), to.c_str(), flags);
}

BOOL DeleteFileW(const char *path_utf8)
{
    if (path_utf8 == nullptr)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    const std::wstring path = msime::text::Utf8ToWide(path_utf8);
    return DeleteFileW(path.c_str());
}
