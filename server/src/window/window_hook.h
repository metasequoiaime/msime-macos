#pragma once

#include <Windows.h>

#include "window/window_bridge_mac.h"

// macOS：参考实现在这里声明低级键盘 / 鼠标钩子（HHOOK、LowLevelKeyboardProc、LowLevelMouseProc）与
// WinEventProc。对应物：
//   WH_KEYBOARD_LL  → 已获辅助功能授权时的 CGEventTap（InstallServerKeyboardHook）；没有授权就不装，
//                     全局快捷键只在授权后可用，Caps Lock 状态直接读系统（不依赖钩子）。
//   WH_MOUSE_LL     → NSEvent 全局鼠标监视（托盘菜单点外面关闭，见 ime_windows_menu.cpp）。
//   SetWinEventHook → NSWorkspace 的激活通知（OnForegroundApplicationChanged）。
// InitServerCapsLockState / GetServerCapsLockState / SyncServerCapsLockState / RestartServerProcess 声明在
// window_bridge_mac.h（ipc 也用）。

void InstallServerKeyboardHook();
void UninstallServerKeyboardHook();
// 前台 app 变了（EVENT_SYSTEM_FOREGROUND 的对应物），主线程。
void OnForegroundApplicationChanged();
// 悬浮工具栏的前台轮询顺带调用：Caps Lock 在本输入法不是当前输入源时被切换也能跟上。
void PollServerCapsLockState();
// 托盘菜单点外面关闭（LowLevelMouseProc 的对应物）。
void InstallTrayMenuMouseHook();
void UninstallTrayMenuMouseHook();
