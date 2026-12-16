#pragma once

// macOS：ipc/ 与 window/ 之间的接缝（input-pipeline 负责人定义，window 负责人实现）。
//
// 参考实现里 server 的 IPC 代码用 PostMessage(::global_hwnd, WM_SHOW_MAIN_WINDOW, …) 这类窗口消息驱动
// 候选窗、悬浮工具栏、托盘菜单和光标状态提示（消息定义在 defines/defines.h，句柄在 defines/globals.h）。
// ipc/*.cpp 原样保留这些调用，只是在 ipc/event_listener_internal.h 末尾把 PostMessage / IsWindow
// 重定向到下面两个函数（见那里的说明），这样窗口这一侧不管最终是 msimeui 的宿主窗口（winshim 的
// PostMessageW）还是别的实现，ipc 都不用改。
//
// 临时实现在 window/window_stub_mac.cpp（候选列表画在一个简单的 NSPanel 里，并回写已绘制代次）；
// window 负责人移植 ime_windows*.cpp 之后删掉那个文件，用真正的窗口过程实现这里的函数（最简单的实现
// 就是转发给 PostMessageW / ::IsWindow）。消息在主线程上异步执行，语义与 Win32 PostMessage 相同：
// 任何线程可调用，同一线程投递的消息按顺序处理，句柄为空或不是本进程的 IME 窗口时返回 FALSE。

#include <Windows.h>

BOOL ImeWindowPostMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
BOOL ImeWindowIsWindow(HWND hwnd);

// 参考实现 main.cpp 的 RegisterCandidateWindowMessage + RegisterIMEWindowsClass + CreateCandidateWindow
// （最后一个在 Windows 上同时跑消息循环，直到退出才返回）。macOS 上消息循环属于 NSApplication，这里只
// 创建候选窗 / 悬浮工具栏 / 托盘菜单 / 光标状态提示的宿主窗口并给 ::global_hwnd* 赋值，随即返回。
// 只在主线程调用。DestroyImeWindows 在 StopImeService 里调用。
bool CreateImeWindows();
void DestroyImeWindows();

// window/window_hook.h 里 ipc 用到的四个函数（那个头带着 Win32 钩子类型，macOS 上不编译）。
// 参考实现在 window_hook.cpp 里用低级键盘钩子跟踪 Caps Lock；macOS 直接读系统状态。
void InitServerCapsLockState();
int GetServerCapsLockState();
// Adopts a Caps Lock state observed by a TSF client, which reads it on the
// foreground thread. Corrects drift the hook cannot see.
void SyncServerCapsLockState(bool enabled);
// 参考实现以 Watchdog 的重启退出码退出；macOS 上退出输入法进程，由系统按需重新拉起。
[[noreturn]] void RestartServerProcess();
