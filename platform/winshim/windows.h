#pragma once

// macOS 上的 Win32 头替身。只提供从 msime-windows 原样搬来的代码真正用到的类型、常量和少量
// 能精确模拟的函数，让平台无关的逻辑可以不改一行地编译；窗口、管道、注册表这类真正的平台
// 代码不在这里模拟，调用点按 macOS 重写。只对本仓自己的目标可见，engine/vendor 看不到它。
//
// 分文件维护，避免多人同时改一个头：
//   msime_win_types.h  基础整型、句柄、几何结构、HRESULT、虚拟键码
//   msime_win_ui.h     ui/（msimeui）需要的窗口消息、光标、按键状态等
//   msime_win_sys.h    server 逻辑需要的系统函数（时间、环境变量、字符串）
#include "msime_win_types.h"
#if __has_include("msime_win_ui.h")
#include "msime_win_ui.h"
#endif
#if __has_include("msime_win_sys.h")
#include "msime_win_sys.h"
#endif
