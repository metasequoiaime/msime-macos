#pragma once

// 设置页（part B）用到的少量宿主窗口状态查询，对应参考实现里的 IsIconic / GetForegroundWindow。
// 参数是 msimeui::mac::GetNSWindow(hwnd) 得到的 NSWindow 指针。实现在 native_page_host_mac.mm。
namespace native_settings
{
// IsIconic(hwnd)：窗口已最小化到程序坞。
bool IsHostWindowMiniaturized(void *nsWindow);
// GetForegroundWindow() == hwnd：本 app 处于前台，且该窗口是 key window。
bool IsHostWindowForeground(void *nsWindow);
} // namespace native_settings
