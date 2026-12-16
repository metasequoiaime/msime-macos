#pragma once

#include <string>
#include <windows.h>
#include <vector>

// macOS：hWnd 只为保持参考实现的签名，弹的是系统级的模态提示框（CFUserNotification），
// 不依附任何窗口。
void ShowErrorMessage(HWND, const std::wstring &);

std::string wstring_to_string(const std::wstring &);
std::wstring string_to_wstring(const std::string &);
// 参考实现里的 SendImeInputs（SendInput 模拟按键把文字打进前台窗口）在 macOS 上没有对应物：
// 输入法进程只通过 IMK client 上屏。参考实现里也没有调用方，已移除（见 docs/porting-log.md）。

namespace CommonUtils
{
// macOS：~/Library/Application Support（参考实现是 %LOCALAPPDATA%）。
std::wstring get_local_appdata_path_w();
std::wstring get_ime_data_path_w();
// Directory holding config.toml. Same as the data directory unless METASEQUOIA_IME_CONFIG_DIR
// redirects it (tests only).
std::wstring get_ime_config_dir_w();
void ensure_ime_data_writable();
std::string get_local_appdata_path();
std::string get_ime_data_path();
std::string get_username();
std::vector<std::wstring> cvt_str_to_vector(std::wstring text);
} // namespace CommonUtils
