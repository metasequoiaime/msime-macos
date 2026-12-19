#pragma once

// 设置 app 用到的系统对话框（macOS 新增）。参考实现在调用点直接用 IFileOpenDialog / IFileSaveDialog、
// ChooseColorW、MessageBoxW；这里是它们的 AppKit 对应物（NSOpenPanel / NSSavePanel / NSColorPanel /
// NSAlert），全部模态运行、只在主线程调用。owner 是设置窗口（msimeui 宿主窗口句柄），可以为空。
//
// 设置页面 A、B 两部分共用（见 docs/porting-log.md「settings」）。

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace settings_mac
{
// 「打开」。extensions 不带点（{"txt", "yaml"}），为空表示不限类型。取消时返回空路径。
std::filesystem::path PromptOpenFile(HWND owner, const std::wstring &title, const std::vector<std::string> &extensions);
// 可多选的「打开」；取消时返回空列表。
std::vector<std::filesystem::path> PromptOpenFiles(HWND owner, const std::wstring &title,
                                                   const std::vector<std::string> &extensions);
// 「另存为」。default_name 是建议的文件名；extensions 的第一个是默认扩展名。存在时系统会先问是否覆盖。
std::filesystem::path PromptSaveFile(HWND owner, const std::wstring &title, const std::wstring &default_name,
                                     const std::vector<std::string> &extensions);
// 「选择文件夹」。
std::filesystem::path PromptFolder(HWND owner, const std::wstring &title);

// 取色（ChooseColorW 的对应物）：模态显示系统颜色面板，关闭面板即确定。返回 0xRRGGBB；用户按 Esc 取消时返回空。
std::optional<std::uint32_t> ChooseColor(HWND owner, std::uint32_t initial_rgb);

enum class AlertButtons
{
    Ok,       // MB_OK
    OkCancel, // MB_OKCANCEL（默认按钮是「取消」，对应 MB_DEFBUTTON2）
    YesNo,    // MB_YESNO
};
enum class AlertStyle
{
    Info,    // MB_ICONINFORMATION
    Warning, // MB_ICONWARNING
    Error,   // MB_ICONERROR
};
// MessageBoxW 的对应物：返回用户是否点了「确定 / 是」。
bool ShowAlert(HWND owner, const std::wstring &text, const std::wstring &caption,
               AlertButtons buttons = AlertButtons::Ok, AlertStyle style = AlertStyle::Info);

// ShellExecuteW(L"open", ...) 的对应物：文件、目录用默认程序打开；http(s) 地址用默认浏览器。
bool OpenPath(const std::filesystem::path &path);
bool OpenUrl(const std::wstring &url);
} // namespace settings_mac
