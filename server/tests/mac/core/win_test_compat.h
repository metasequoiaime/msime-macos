#pragma once

// server-core 测试的 Win32 替身（只给测试用，-include 强制包含）。参考实现的测试用
// SetEnvironmentVariableW / _wputenv_s 隔离数据目录、用 CreateFileW 抓住文件。这些都是测试脚手架，
// 不是被测逻辑：在这里按 POSIX 实现，让测试源文件尽量保持原样。
//
// 注意：macOS 上打开着的文件不妨碍改名和删除（没有共享冲突），依赖「文件被占用」的断言在
// 移植版测试里按 macOS 语义改写，见各测试文件里的 macOS 注释。

#include <windows.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "platform/mac/string_convert.h"

#ifndef ERROR_ENVVAR_NOT_FOUND
#define ERROR_ENVVAR_NOT_FOUND 203L
#endif

inline DWORD GetEnvironmentVariableW(const wchar_t *name, wchar_t *buffer, DWORD size)
{
    const char *value = std::getenv(msime::text::WideToUtf8(name).c_str());
    if (value == nullptr)
    {
        SetLastError(ERROR_ENVVAR_NOT_FOUND);
        return 0;
    }
    const std::wstring wide = msime::text::Utf8ToWide(value);
    if (wide.size() + 1 > size)
        return static_cast<DWORD>(wide.size() + 1);
    std::wmemcpy(buffer, wide.c_str(), wide.size() + 1);
    SetLastError(ERROR_SUCCESS);
    return static_cast<DWORD>(wide.size());
}

inline BOOL SetEnvironmentVariableW(const wchar_t *name, const wchar_t *value)
{
    const std::string key = msime::text::WideToUtf8(name);
    if (value == nullptr)
        return ::unsetenv(key.c_str()) == 0;
    return ::setenv(key.c_str(), msime::text::WideToUtf8(value).c_str(), 1) == 0;
}

// _wputenv_s(name, L"") 在 CRT 里等于删除这个变量。
inline int _wputenv_s(const wchar_t *name, const wchar_t *value)
{
    const std::string key = msime::text::WideToUtf8(name);
    if (value == nullptr || *value == L'\0')
        return ::unsetenv(key.c_str());
    return ::setenv(key.c_str(), msime::text::WideToUtf8(value).c_str(), 1);
}

// path::c_str() 在 macOS 上是 UTF-8 的 const char*。
inline int _wputenv_s(const wchar_t *name, const char *value_utf8)
{
    const std::string key = msime::text::WideToUtf8(name);
    if (value_utf8 == nullptr || *value_utf8 == '\0')
        return ::unsetenv(key.c_str());
    return ::setenv(key.c_str(), value_utf8, 1);
}

inline int _wdupenv_s(wchar_t **buffer, size_t *size, const wchar_t *name)
{
    *buffer = nullptr;
    if (size)
        *size = 0;
    const char *value = std::getenv(msime::text::WideToUtf8(name).c_str());
    if (value == nullptr)
        return 0;
    const std::wstring wide = msime::text::Utf8ToWide(value);
    auto *copy = static_cast<wchar_t *>(std::malloc((wide.size() + 1) * sizeof(wchar_t)));
    if (copy == nullptr)
        return ENOMEM;
    std::wmemcpy(copy, wide.c_str(), wide.size() + 1);
    *buffer = copy;
    if (size)
        *size = wide.size() + 1;
    return 0;
}

inline BOOL SetEnvironmentVariableW(const wchar_t *name, const char *value_utf8)
{
    const std::string key = msime::text::WideToUtf8(name);
    if (value_utf8 == nullptr)
        return ::unsetenv(key.c_str()) == 0;
    return ::setenv(key.c_str(), value_utf8, 1) == 0;
}

// 系统多字节代码页：macOS 上就是 UTF-8。
inline UINT GetACP()
{
    return CP_UTF8;
}

// ---- 抓住一个文件（参考实现用来模拟「Server 正映射着模型」）----------------------------------------
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 0x00000001u
#define FILE_SHARE_WRITE 0x00000002u
#define FILE_SHARE_DELETE 0x00000004u
#define OPEN_EXISTING 3u
#define FILE_ATTRIBUTE_READONLY 0x00000001u
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010u
#define FILE_ATTRIBUTE_NORMAL 0x00000080u
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu

// 只实现 OPEN_EXISTING 的只读 / 读写打开。返回的 HANDLE 是 fd + 1（0 号 fd 不会被当成空句柄）。
inline HANDLE CreateFileW(const char *path_utf8, DWORD access, DWORD, void *, DWORD, DWORD, HANDLE)
{
    const int flags = (access & GENERIC_WRITE) ? O_RDWR : O_RDONLY;
    const int fd = ::open(path_utf8, flags | O_CLOEXEC);
    if (fd < 0)
        return INVALID_HANDLE_VALUE;
    return reinterpret_cast<HANDLE>(static_cast<intptr_t>(fd) + 1);
}

inline HANDLE CreateFileW(const wchar_t *path, DWORD access, DWORD share, void *security, DWORD disposition,
                          DWORD attributes, HANDLE templ)
{
    return CreateFileW(msime::text::WideToUtf8(path).c_str(), access, share, security, disposition, attributes,
                       templ);
}

inline BOOL CloseHandle(HANDLE handle)
{
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE)
        return FALSE;
    return ::close(static_cast<int>(reinterpret_cast<intptr_t>(handle) - 1)) == 0;
}

// 只读属性 = 属主没有写权限。
inline DWORD GetFileAttributesW(const char *path_utf8)
{
    struct stat info{};
    if (::stat(path_utf8, &info) != 0)
        return INVALID_FILE_ATTRIBUTES;
    DWORD attributes = S_ISDIR(info.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    if ((info.st_mode & S_IWUSR) == 0)
        attributes |= FILE_ATTRIBUTE_READONLY;
    return attributes;
}

inline BOOL SetFileAttributesW(const char *path_utf8, DWORD attributes)
{
    struct stat info{};
    if (::stat(path_utf8, &info) != 0)
        return FALSE;
    mode_t mode = info.st_mode & 07777;
    if (attributes & FILE_ATTRIBUTE_READONLY)
        mode &= static_cast<mode_t>(~(S_IWUSR | S_IWGRP | S_IWOTH));
    else
        mode |= S_IWUSR;
    return ::chmod(path_utf8, mode) == 0;
}

inline DWORD GetFileAttributesW(const wchar_t *path)
{
    return GetFileAttributesW(msime::text::WideToUtf8(path).c_str());
}

inline BOOL SetFileAttributesW(const wchar_t *path, DWORD attributes)
{
    return SetFileAttributesW(msime::text::WideToUtf8(path).c_str(), attributes);
}

// 保险：不经 ctest 直接运行测试程序时，凭证用例也不能去用户的登录钥匙串里建测试密钥。
namespace msime_test_guard
{
inline const bool kKeychainIsolated = [] {
    if (std::getenv("METASEQUOIA_IME_KEYCHAIN_PATH") == nullptr)
    {
        const char *temp = std::getenv("METASEQUOIA_IME_TEST_TEMP");
        std::string base = temp && temp[0] == '/' ? std::string(temp) : std::string("/tmp");
        const std::string path = base + "/msime-test-" + std::to_string(::getpid()) + ".keychain-db";
        ::setenv("METASEQUOIA_IME_KEYCHAIN_PATH", path.c_str(), 1);
    }
    if (std::getenv("METASEQUOIA_IME_CREDENTIAL_SERVICE") == nullptr)
        ::setenv("METASEQUOIA_IME_CREDENTIAL_SERVICE", "com.metasequoiaime.credential-protection.test", 1);
    return true;
}();
} // namespace msime_test_guard
