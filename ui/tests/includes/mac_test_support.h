#pragma once

// macOS 上替代参考实现测试里的 Win32 调用：隐藏的宿主窗口（代替 CreateWindowExW(L"STATIC")）、临时目录、
// 窗口渲染目标的设备 DPI（96 × backing scale，代替 GetDpiForWindow）。
#include <windows.h>

#include "msimeui/mac/HostWindow.h"
#include "string_convert.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

namespace test
{
inline HWND CreateHiddenHostWindow(int width, int height, const wchar_t *title = L"")
{
    return msimeui::mac::CreateHostWindow(0, title, WS_POPUP, 0, 0, width, height, nullptr, DefWindowProcW, nullptr);
}

inline float WindowDeviceDpi(HWND hwnd)
{
    return static_cast<float>(std::lround(96.0 * msimeui::mac::HostBackingScale(hwnd)));
}

// 以 '/' 结尾的临时目录（对应 GetTempPathW）。
inline std::wstring TempDirectory()
{
    const char *tmp = std::getenv("TMPDIR");
    std::string dir = tmp && *tmp ? tmp : "/tmp/";
    if (dir.back() != '/')
        dir.push_back('/');
    return msime::text::Utf8ToWide(dir);
}

inline bool WriteWholeFile(const std::wstring &path, const void *data, size_t size)
{
    FILE *file = std::fopen(msime::text::WideToUtf8(path).c_str(), "wb");
    if (!file)
        return false;
    const bool ok = std::fwrite(data, 1, size, file) == size;
    std::fclose(file);
    return ok;
}

inline void DeleteWholeFile(const std::wstring &path)
{
    unlink(msime::text::WideToUtf8(path).c_str());
}

inline bool FileExists(const std::wstring &path)
{
    return access(msime::text::WideToUtf8(path).c_str(), F_OK) == 0;
}
} // namespace test
