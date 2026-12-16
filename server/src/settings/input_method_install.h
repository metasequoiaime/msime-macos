#pragma once

#include <Windows.h>

// macOS：把输入法注册给系统并启用它的输入源（TISRegisterInputSource + TISEnableInputSource，
// bundle id com.metasequoiaime.inputmethod.MetasequoiaIME），对应参考实现把 TSF profile 写进当前用户
// 键盘列表（InstallLayoutOrTip）。安装脚本以当前用户身份运行
// MetasequoiaImeSettings.app/Contents/MacOS/MetasequoiaImeSettings --register-profile 来做这一步。
// 只能在主线程调用（HIToolbox）。

namespace input_method_install
{

// Idempotent: does nothing when every input source of the bundle is already enabled. False means the input
// method is still missing from the user's input sources afterwards.
bool EnsureInKeyboardList();

// Called first thing in main. Returns the exit code when the command line is --register-profile, otherwise -1 and
// the settings window starts normally. commandLine 是去掉程序名之后的参数串（参考实现 wWinMain 的 lpCmdLine）。
int RunRegisterProfileIfRequested(const wchar_t *commandLine);
// 同上，直接吃 main 的 argc / argv。
int RunRegisterProfileIfRequested(int argc, const char *const *argv);

} // namespace input_method_install
