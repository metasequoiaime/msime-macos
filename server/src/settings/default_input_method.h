#pragma once

// 把水杉设为当前用户的「默认」输入法。
//
// 只在设置页用户主动点击时调用，绝不在启动或升级时静默改写。
//
// macOS：系统没有 Windows 那种「语言列表里排第一 = 默认」的概念：已启用的输入源都在菜单栏的
// 输入法菜单里，「默认」只能理解为「已启用、并且是当前选中的输入源」。所以：
//   enabled    = 水杉的输入源已在「系统设置 → 键盘 → 输入法」里启用
//   is_default = 当前选中的键盘输入源属于水杉
// SetAsDefault 先注册并启用（TISRegisterInputSource / TISEnableInputSource），再切换过去
// （TISSelectInputSource）。只在主线程调用（HIToolbox）。

#include <Windows.h>

#include <string>

namespace default_input_method
{

struct Status
{
    bool enabled = false;    // 水杉的输入源已启用
    bool is_default = false; // 当前选中的输入源是水杉
};

Status QueryStatus();

// 先确保水杉已启用，再切换过去；完成后按系统状态复核。失败时 error 给出人类可读原因。
bool SetAsDefault(std::string &error);

// 打开系统的键盘设置（输入法列表），供 API 失败或用户想手动调整时使用。owner 只为保持签名。
void OpenSystemSettings(HWND owner);

} // namespace default_input_method
