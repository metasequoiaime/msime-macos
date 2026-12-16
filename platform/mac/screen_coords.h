#pragma once

#include <vector>

// 进程内统一的屏幕坐标：主屏左上角为原点、Y 向下、单位 point（见 docs/PORTING.md）。
// 只在和 AppKit 交接时用下面这几个函数翻转。实现在 screen_coords.mm。
namespace msime::mac
{
struct ScreenRect
{
    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;
};

// 主屏（菜单栏所在屏）的高度，翻转用。
double PrimaryScreenHeight();
// Cocoa 全局坐标（左下原点）的矩形 → 左上原点坐标。
ScreenRect FromCocoaRect(double x, double y, double width, double height);
// 左上原点坐标 → Cocoa 全局坐标（左下原点）。
ScreenRect ToCocoaRect(const ScreenRect &rect);
// 包含该点的屏幕的可见区域（去掉菜单栏和 Dock），左上原点坐标。没有屏幕包含它时取最近的屏幕。
ScreenRect WorkAreaForPoint(double x, double y);
// 包含该点的屏幕的完整区域，左上原点坐标。
ScreenRect MonitorAreaForPoint(double x, double y);
// 该点所在屏幕的 backing scale（1、2 或 3）。
double BackingScaleForPoint(double x, double y);

// 以下由 server-core 追加（参考实现 window_utils 里 EnumDisplayMonitors / GetCursorPos 的对应物）。
// 全部屏幕的区域（work_area 为 true 时取可见区域），左上原点坐标，主屏在第一个。
std::vector<ScreenRect> AllScreenRects(bool work_area);
// 鼠标指针的全局位置（左上原点、point）。
bool CursorPosition(double &x, double &y);
// 前台 app（NSWorkspace.frontmostApplication）是否有一个普通层级的窗口铺满了它所在的整块屏幕
// （全屏空间里的 app、无边框全屏的游戏 / 播放器）。参考实现 CheckFullscreen 的对应物。
bool IsFrontmostApplicationFullscreen();
} // namespace msime::mac
