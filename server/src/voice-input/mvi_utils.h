#pragma once

#include <windows.h>

namespace mvi_utils
{
// 语音条锚定所用的显示器：前台窗口所在显示器。
// macOS：没有 HMONITOR，也看不到别的进程的前台窗口句柄。这里取 IMK 前端报告的焦点客户端
// （VoiceInput::SetFocusedClient 的 pid）在 CGWindowList 里最靠前的普通窗口所在的屏幕；
// 不知道 pid 或找不到窗口时用鼠标所在的屏幕。坐标是进程内统一的左上原点 point 坐标。
struct MonitorMetrics
{
    RECT full{}; // 整屏，用于水平居中
    RECT work{}; // 可见区域（去掉菜单栏和 Dock），用于贴底
};
MonitorMetrics GetForegroundMonitorMetrics();
// 包含该矩形中心的屏幕（找不到时取最近的屏幕），给显示器布局变化后的重新定位用。
MonitorMetrics GetMonitorMetricsForRect(const RECT &rect);
// 目标显示器的有效缩放。macOS 上业务坐标就是 point，Retina 由 CoreGraphics 的 backing scale
// 处理（docs/PORTING.md「坐标与 DPI」），所以恒为 1。
float GetForegroundMonitorScale();
} // namespace mvi_utils
