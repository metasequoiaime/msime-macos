#pragma once

// server 逻辑需要的 Win32 系统函数替身（负责人：server-core）。只收语义能精确对上的：
// 时间、计时、休眠、进程 / 线程 id、线程局部的 last-error、UTF-8 ↔ wchar_t 转换、同卷改名。
// 注册表、命名管道、窗口消息、DPAPI、WinHTTP 一律不在这里模拟，调用点按 macOS 重写。
//
// 实现在 platform/mac/win_sys.cpp（msime_platform）。
//
// 注意 wchar_t 在 macOS 上是 32 位：MultiByteToWideChar / WideCharToMultiByte 的「宽字符个数」
// 是 UTF-32 码点数，不是 UTF-16 码元数；对只按返回值分配缓冲、再原样转回的调用方，这与 Win32
// 的行为一致。

#include "msime_win_types.h"

#include <cstring>

using LSTATUS = LONG;
using NTSTATUS = LONG;

// 窗口消息号的基准值（server 的 defines/defines.h 用它们定义 WM_APPLY_IME_CONFIG 等私有消息号；
// macOS 上这些号码只作为进程内通知的标识，见 config/ime_config.h 的 SetImeServerWindowMessageSink）。
#ifndef WM_USER
#define WM_USER 0x0400
#endif
#ifndef WM_APP
#define WM_APP 0x8000
#endif

#ifndef INFINITE
#define INFINITE 0xFFFFFFFFu
#endif

// ---- last error -------------------------------------------------------------------------------
#define ERROR_SUCCESS 0L
#define NO_ERROR 0L
#define ERROR_INVALID_FUNCTION 1L
#define ERROR_FILE_NOT_FOUND 2L
#define ERROR_PATH_NOT_FOUND 3L
#define ERROR_ACCESS_DENIED 5L
#define ERROR_INVALID_HANDLE 6L
#define ERROR_NOT_ENOUGH_MEMORY 8L
#define ERROR_NOT_SAME_DEVICE 17L
#define ERROR_SHARING_VIOLATION 32L
#define ERROR_LOCK_VIOLATION 33L
#define ERROR_FILE_EXISTS 80L
#define ERROR_INVALID_PARAMETER 87L
#define ERROR_INSUFFICIENT_BUFFER 122L
#define ERROR_DIR_NOT_EMPTY 145L
#define ERROR_ALREADY_EXISTS 183L
#define ERROR_NO_UNICODE_TRANSLATION 1113L
#define ERROR_TIMEOUT 1460L

DWORD GetLastError();
void SetLastError(DWORD error);

// ---- 时间 -------------------------------------------------------------------------------------
struct SYSTEMTIME
{
    WORD wYear = 0;
    WORD wMonth = 0;
    WORD wDayOfWeek = 0;
    WORD wDay = 0;
    WORD wHour = 0;
    WORD wMinute = 0;
    WORD wSecond = 0;
    WORD wMilliseconds = 0;
};
using LPSYSTEMTIME = SYSTEMTIME *;

struct FILETIME
{
    DWORD dwLowDateTime = 0;
    DWORD dwHighDateTime = 0;
};
using LPFILETIME = FILETIME *;

void GetLocalTime(LPSYSTEMTIME time);
void GetSystemTime(LPSYSTEMTIME time);
// 100ns 刻度、自 1601-01-01 UTC 起。
void GetSystemTimeAsFileTime(LPFILETIME time);
// 单调时钟（mach_continuous_time，含睡眠时间，与 Win32 一致）。
ULONGLONG GetTickCount64();
DWORD GetTickCount();
void Sleep(DWORD milliseconds);

// ---- 进程 / 线程 ------------------------------------------------------------------------------
DWORD GetCurrentProcessId();
DWORD GetCurrentThreadId();

// ---- 字符串 -----------------------------------------------------------------------------------
#define CP_ACP 0u
#define CP_OEMCP 1u
#define CP_UTF8 65001u
#define MB_ERR_INVALID_CHARS 0x00000008u
#define WC_ERR_INVALID_CHARS 0x00000080u

// 只支持 CP_UTF8（CP_ACP / CP_OEMCP 在 macOS 上按 UTF-8 处理：系统的多字节编码就是 UTF-8）。
// cchMultiByte / cchWideChar 为 -1 时按 NUL 结尾处理且结果计入 NUL，与 Win32 相同。
int MultiByteToWideChar(UINT code_page, DWORD flags, LPCSTR multi_byte, int multi_byte_count, LPWSTR wide,
                        int wide_count);
int WideCharToMultiByte(UINT code_page, DWORD flags, LPCWSTR wide, int wide_count, LPSTR multi_byte,
                        int multi_byte_count, LPCSTR default_char, BOOL *used_default_char);

inline int lstrlenW(LPCWSTR text)
{
    return text ? static_cast<int>(std::wcslen(text)) : 0;
}

#define ZeroMemory(destination, length) std::memset((destination), 0, (length))
#define CopyMemory(destination, source, length) std::memcpy((destination), (source), (length))
#define MoveMemory(destination, source, length) std::memmove((destination), (source), (length))
#define FillMemory(destination, length, fill) std::memset((destination), (fill), (length))
// 不会被优化掉的清零（memset_s）。
void *SecureZeroMemory(void *destination, SIZE_T length);

// ---- 文件 -------------------------------------------------------------------------------------
#define MOVEFILE_REPLACE_EXISTING 0x00000001u
#define MOVEFILE_COPY_ALLOWED 0x00000002u
#define MOVEFILE_WRITE_THROUGH 0x00000008u

// rename(2)：同卷原子替换。不带 MOVEFILE_REPLACE_EXISTING 时目标已存在就失败
// （ERROR_ALREADY_EXISTS）；不带 MOVEFILE_COPY_ALLOWED 时跨卷失败（ERROR_NOT_SAME_DEVICE），
// 带了则复制后删除源。MOVEFILE_WRITE_THROUGH 先 fsync 源文件再改名。
BOOL MoveFileExW(LPCWSTR existing, LPCWSTR replacement, DWORD flags);
BOOL DeleteFileW(LPCWSTR path);
// std::filesystem::path::c_str() 在 Windows 上是 const wchar_t*，在 macOS 上是 UTF-8 的 const char*。
// 这两个重载让 MoveFileExW(temp.c_str(), path.c_str(), …) 这种原样搬来的调用点不用改。
BOOL MoveFileExW(const char *existing_utf8, const char *replacement_utf8, DWORD flags);
BOOL DeleteFileW(const char *path_utf8);
