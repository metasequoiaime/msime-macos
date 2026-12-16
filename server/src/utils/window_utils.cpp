#include "window_utils.h"
#include "config/ime_config.h"
#include "defines/globals.h"
#include "platform/mac/screen_coords.h"
#include "platform/mac/system_settings.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <utility>
#include <vector>

// macOS 版。参考实现这一文件全是 Win32 的显示器 / 窗口 / DWM 调用；这里把它们换成
// platform/mac/screen_coords.h（NSScreen，左上原点 point），候选窗定位、半屏上限、贴边这些
// 纯计算原样保留。DPI 规则见 docs/PORTING.md：1 point = 1 DIP，缩放恒为 1。

namespace
{
double g_max_vertical_container_height_dip = ::DEFAULT_WINDOW_HEIGHT_DIP;

std::mutex &HooksMutex()
{
    static std::mutex mutex;
    return mutex;
}

WindowUtilsHwndHooks &Hooks()
{
    static WindowUtilsHwndHooks hooks;
    return hooks;
}

bool QueryWindowRect(HWND hwnd, RECT &rect)
{
    std::function<bool(HWND, RECT &)> query;
    {
        std::lock_guard<std::mutex> lock(HooksMutex());
        query = Hooks().get_window_rect;
    }
    return hwnd && query && query(hwnd, rect);
}

RECT ToRect(const msime::mac::ScreenRect &area)
{
    RECT rect{};
    rect.left = static_cast<LONG>(std::lround(area.x));
    rect.top = static_cast<LONG>(std::lround(area.y));
    rect.right = static_cast<LONG>(std::lround(area.x + area.width));
    rect.bottom = static_cast<LONG>(std::lround(area.y + area.height));
    return rect;
}

MonitorCoordinates ToCoordinates(const msime::mac::ScreenRect &area)
{
    const RECT rect = ToRect(area);
    MonitorCoordinates coordinates{};
    coordinates.left = rect.left;
    coordinates.top = rect.top;
    coordinates.right = rect.right;
    coordinates.bottom = rect.bottom;
    return coordinates;
}

// 参考实现的 MonitorWorkAreaCoordinatesFromHandle(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST))：
// 候选窗要避开菜单栏与 Dock，所以取可见区域。
MonitorCoordinates MonitorWorkAreaCoordinatesFromPoint(POINT pt)
{
    return ToCoordinates(msime::mac::WorkAreaForPoint(pt.x, pt.y));
}

MonitorCoordinates MonitorCoordinatesFromPoint(POINT pt)
{
    return ToCoordinates(msime::mac::MonitorAreaForPoint(pt.x, pt.y));
}

void OffsetRectBy(RECT &rect, int dx, int dy)
{
    rect.left += dx;
    rect.right += dx;
    rect.top += dy;
    rect.bottom += dy;
}

// 最近的屏幕：中心点落在某块屏上就是它，否则取距离最近的（MONITOR_DEFAULTTONEAREST）。
int NearestScreenIndex(const std::vector<RECT> &screens, POINT pt)
{
    int best = -1;
    long long best_distance = 0;
    for (size_t index = 0; index < screens.size(); ++index)
    {
        const RECT &screen = screens[index];
        if (pt.x >= screen.left && pt.x < screen.right && pt.y >= screen.top && pt.y < screen.bottom)
        {
            return static_cast<int>(index);
        }
        const long long dx = (std::max)({static_cast<long long>(screen.left) - pt.x, 0LL,
                                         static_cast<long long>(pt.x) - (screen.right - 1)});
        const long long dy = (std::max)({static_cast<long long>(screen.top) - pt.y, 0LL,
                                         static_cast<long long>(pt.y) - (screen.bottom - 1)});
        const long long distance = dx * dx + dy * dy;
        if (best < 0 || distance < best_distance)
        {
            best = static_cast<int>(index);
            best_distance = distance;
        }
    }
    return best;
}

std::vector<RECT> ScreenRects(ScreenArea area)
{
    std::vector<RECT> rects;
    for (const auto &screen : msime::mac::AllScreenRects(area == ScreenArea::WorkArea))
    {
        rects.push_back(ToRect(screen));
    }
    return rects;
}

// 参考实现用 GDI 区域求「窗口矩形减去全部屏幕区域的并集是否为空」。这里做同样的矩形差集：
// 逐块屏幕从剩余碎片里挖掉，剩下的碎片为空就是被完整覆盖。
bool IsRectInsideVisibleScreens(const RECT &rect, ScreenArea area)
{
    const std::vector<RECT> screens = ScreenRects(area);
    if (screens.empty())
    {
        return true;
    }
    std::vector<RECT> remaining{rect};
    for (const RECT &screen : screens)
    {
        std::vector<RECT> next;
        for (const RECT &piece : remaining)
        {
            const LONG left = (std::max)(piece.left, screen.left);
            const LONG top = (std::max)(piece.top, screen.top);
            const LONG right = (std::min)(piece.right, screen.right);
            const LONG bottom = (std::min)(piece.bottom, screen.bottom);
            if (left >= right || top >= bottom)
            {
                next.push_back(piece);
                continue;
            }
            if (piece.top < top)
                next.push_back(RECT{piece.left, piece.top, piece.right, top});
            if (bottom < piece.bottom)
                next.push_back(RECT{piece.left, bottom, piece.right, piece.bottom});
            if (piece.left < left)
                next.push_back(RECT{piece.left, top, left, bottom});
            if (right < piece.right)
                next.push_back(RECT{right, top, piece.right, bottom});
        }
        remaining = std::move(next);
        if (remaining.empty())
        {
            return true;
        }
    }
    return remaining.empty();
}
} // namespace

void SetWindowUtilsHwndHooks(WindowUtilsHwndHooks hooks)
{
    std::lock_guard<std::mutex> lock(HooksMutex());
    Hooks() = std::move(hooks);
}

bool GetMonitorAreasFromHandle(HMONITOR monitor, MonitorCoordinates *monitor_area, MonitorCoordinates *work_area)
{
    const auto index = reinterpret_cast<std::uintptr_t>(monitor);
    const auto monitors = msime::mac::AllScreenRects(false);
    const auto works = msime::mac::AllScreenRects(true);
    if (index == 0 || index > monitors.size() || index > works.size())
    {
        return false;
    }
    if (monitor_area)
        *monitor_area = ToCoordinates(monitors[index - 1]);
    if (work_area)
        *work_area = ToCoordinates(works[index - 1]);
    return true;
}

bool KeepRectOnVisibleScreens(RECT &rect, ScreenArea area, HMONITOR *monitor, const RECT &offscreenInsets)
{
    RECT content{rect.left + offscreenInsets.left, rect.top + offscreenInsets.top, rect.right - offscreenInsets.right,
                 rect.bottom - offscreenInsets.bottom};
    if (content.right <= content.left || content.bottom <= content.top)
    {
        content = rect;
    }
    if (IsRectInsideVisibleScreens(content, area))
    {
        return false;
    }

    // Nearest monitor of the rect's center instead of MonitorFromRect: a host
    // straddling a seam must keep the side the user dropped it on, and a host
    // beyond every screen must come back towards where it was pushed.
    const POINT center{content.left + (content.right - content.left) / 2,
                       content.top + (content.bottom - content.top) / 2};
    // macOS：MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST) + GetMonitorInfo 换成屏幕列表里
    // 离中心点最近的那一块；HMONITOR 交回「序号 + 1」（GetMonitorAreasFromHandle 换回区域）。
    const std::vector<RECT> screens = ScreenRects(area);
    const int target = NearestScreenIndex(screens, center);
    if (target < 0)
    {
        return false;
    }
    if (monitor)
    {
        *monitor = reinterpret_cast<HMONITOR>(static_cast<std::uintptr_t>(target) + 1);
    }

    const RECT &bounds = screens[static_cast<size_t>(target)];
    const int width = content.right - content.left;
    const int height = content.bottom - content.top;
    const int maxX = (std::max)(static_cast<int>(bounds.left), static_cast<int>(bounds.right) - width);
    const int maxY = (std::max)(static_cast<int>(bounds.top), static_cast<int>(bounds.bottom) - height);
    const int x = (std::max)(static_cast<int>(bounds.left), (std::min)(static_cast<int>(content.left), maxX));
    const int y = (std::max)(static_cast<int>(bounds.top), (std::min)(static_cast<int>(content.top), maxY));
    if (x == content.left && y == content.top)
    {
        return false;
    }
    OffsetRectBy(rect, x - content.left, y - content.top);
    return true;
}

void ClipWindowToVisibleScreens(HWND /*hwnd*/, ScreenArea /*area*/, HRGN /*shape*/)
{
    // macOS：参考实现用 SetWindowRgn 把伸出屏幕边缘、盖住任务栏的那部分窗口裁掉不画。NSWindow
    // 伸出屏幕的部分本来就不显示，也不会盖住菜单栏（窗口层级在菜单栏之下）或抢走 Dock 的点击，
    // 所以这里是空操作。窗口自己的不规则形状由 window 模块用透明背景实现。
}

bool SystemAnimationsEnabled()
{
    // SPI_GETCLIENTAREAANIMATION 的对应物：「辅助功能 → 显示 → 减弱动态效果」。
    return msime::mac::SystemAnimationsEnabled();
}

bool IsWindowInMoveSizeLoop(HWND hwnd)
{
    // 参考实现问 USER32（GUI_INMOVESIZE）而不是自己镜像 WM_ENTERSIZEMOVE。macOS 由 window 模块
    // 在拖动开始 / 结束时自己记，经 SetWindowUtilsHwndHooks 交给这里。
    std::function<bool(HWND)> query;
    {
        std::lock_guard<std::mutex> lock(HooksMutex());
        query = Hooks().is_in_move_size_loop;
    }
    return hwnd && query && query(hwnd);
}

POINT PlaceResizedHost(HWND hwnd, int width, int height, const RECT *suggestedRect, const RECT &offscreenInsets,
                       const RECT *previousInsets)
{
    RECT target{};
    if (suggestedRect)
    {
        target = *suggestedRect;
    }
    else
    {
        QueryWindowRect(hwnd, target);
    }
    // Keep the visible part still when the margin around it changes size;
    // anchoring the host's own top-left would shift it by the difference.
    const bool insetsChanged = previousInsets && !suggestedRect &&
                               !(previousInsets->left == offscreenInsets.left && previousInsets->top == offscreenInsets.top &&
                                 previousInsets->right == offscreenInsets.right &&
                                 previousInsets->bottom == offscreenInsets.bottom);
    if (insetsChanged)
    {
        target.left += previousInsets->left - offscreenInsets.left;
        target.top += previousInsets->top - offscreenInsets.top;
    }
    target.right = target.left + width;
    target.bottom = target.top + height;
    // A caption drag owns the position until it ends (WM_EXITSIZEMOVE clamps
    // then). Clamping mid-drag fights the move loop and snaps the host back to
    // the screen it came from.
    if (!IsWindowInMoveSizeLoop(hwnd))
    {
        // A changed margin re-checks the visible part against the work area,
        // as the end of a drag does, so rounding cannot tuck it under the taskbar.
        KeepRectOnVisibleScreens(target, insetsChanged ? ScreenArea::WorkArea : ScreenArea::Monitor, nullptr,
                                 offscreenInsets);
    }
    return {target.left, target.top};
}

// macOS：1 point = 1 DIP（docs/PORTING.md），Retina 的 backing scale 由 CoreGraphics 处理，
// 业务代码看到的缩放恒为 1。
FLOAT GetWindowScale(HWND /*hwnd*/)
{
    return 1.0f;
}

FLOAT GetForegroundWindowScale()
{
    return 1.0f;
}

FLOAT GetScaleForPoint(POINT /*pt*/)
{
    return 1.0f;
}

ResolvedCandidateScale ResolveCandidateScaleForCaret(POINT caret)
{
    // 参考实现只在 RDP 会话里改用前台窗口的 DPI；macOS 没有这条路径。
    return {GetScaleForPoint(caret), CandidateScaleSource::Monitor};
}

HalfScreenDipLimits QueryHalfScreenDipLimitsForPoint(POINT pt)
{
    HalfScreenDipLimits limits{};
    limits.scale = GetScaleForPoint(pt);
    if (limits.scale <= 0.0f)
    {
        limits.scale = 1.0f;
    }
    limits.monitor = GetMonitorCoordinatesFromPoint(pt);
    const double monitorWidthPx = static_cast<double>((std::max)(1, limits.monitor.right - limits.monitor.left));
    const double monitorHeightPx = static_cast<double>((std::max)(1, limits.monitor.bottom - limits.monitor.top));
    limits.maxWidthDip = (monitorWidthPx * 0.5) / static_cast<double>(limits.scale);
    limits.maxHeightDip = (monitorHeightPx * 0.5) / static_cast<double>(limits.scale);
    return limits;
}

HalfScreenDipLimits QueryHalfScreenDipLimitsForHwnd(HWND hwnd)
{
    RECT windowRect{};
    if (hwnd && QueryWindowRect(hwnd, windowRect))
    {
        POINT anchor{windowRect.left + (windowRect.right - windowRect.left) / 2,
                     windowRect.top + (windowRect.bottom - windowRect.top) / 2};
        HalfScreenDipLimits limits = QueryHalfScreenDipLimitsForPoint(anchor);
        // Prefer the HWND's own DPI once it has landed on a monitor.
        const FLOAT hwndScale = GetWindowScale(hwnd);
        if (hwndScale > 0.0f)
        {
            const double monitorWidthPx =
                static_cast<double>((std::max)(1, limits.monitor.right - limits.monitor.left));
            const double monitorHeightPx =
                static_cast<double>((std::max)(1, limits.monitor.bottom - limits.monitor.top));
            limits.scale = hwndScale;
            limits.maxWidthDip = (monitorWidthPx * 0.5) / static_cast<double>(limits.scale);
            limits.maxHeightDip = (monitorHeightPx * 0.5) / static_cast<double>(limits.scale);
        }
        return limits;
    }
    POINT origin{0, 0};
    return QueryHalfScreenDipLimitsForPoint(origin);
}

double ClampWidthDipToHalfScreen(double widthDip, const HalfScreenDipLimits &limits)
{
    if (limits.maxWidthDip > 0.0)
    {
        return (std::min)(widthDip, limits.maxWidthDip);
    }
    return widthDip;
}

double ClampHeightDipToHalfScreen(double heightDip, const HalfScreenDipLimits &limits)
{
    if (limits.maxHeightDip > 0.0)
    {
        return (std::min)(heightDip, limits.maxHeightDip);
    }
    return heightDip;
}

MonitorCoordinates GetMonitorCoordinatesFromPoint(POINT pt)
{
    return MonitorWorkAreaCoordinatesFromPoint(pt);
}

bool IsForegroundD3DExclusiveFullscreen()
{
    // macOS 没有 D3D 独占全屏：全屏的游戏也是普通窗口（或全屏空间），输入法面板照常能盖在上面。
    return false;
}

//+---------------------------------------------------------------------------
//
// GetMonitorCoordinates
//
//----------------------------------------------------------------------------

MonitorCoordinates GetMonitorCoordinates()
{
    // 参考实现取前台窗口所在显示器（MonitorFromWindow(GetForegroundWindow())）。别的进程的窗口在
    // 这里拿不到，换成鼠标指针所在的屏幕：用户正在操作的那块屏。
    double x = 0;
    double y = 0;
    if (!msime::mac::CursorPosition(x, y))
    {
        return GetMainMonitorCoordinates();
    }
    POINT pt{static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(y))};
    return MonitorCoordinatesFromPoint(pt);
}

/**
 * @brief Get the Main Monitor Coordinates
 *
 * @return MonitorCoordinates
 */
MonitorCoordinates GetMainMonitorCoordinates()
{
    // 主屏（菜单栏所在屏）的左上角就是全局坐标原点。
    const auto screens = msime::mac::AllScreenRects(false);
    if (screens.empty())
    {
        return MonitorCoordinates{};
    }
    return ToCoordinates(screens.front());
}

/**
 * @brief Get the Taskbar Height
 *
 * @return int
 */
int GetTaskbarHeight()
{
    // 任务栏的对应物是 Dock：主屏完整区域与可见区域在底 / 左 / 右三边的差（顶边是菜单栏，不算）。
    const auto monitors = msime::mac::AllScreenRects(false);
    const auto works = msime::mac::AllScreenRects(true);
    if (monitors.empty() || works.empty())
        return 0;
    const RECT monitor = ToRect(monitors.front());
    const RECT work = ToRect(works.front());
    const int bottom = monitor.bottom - work.bottom;
    const int left = work.left - monitor.left;
    const int right = monitor.right - work.right;
    return (std::max)({bottom, left, right, 0});
}

int AdjustCandidateWindowPosition(                  //
    const POINT *point,                             //
    const std::pair<double, double> &containerSize, //
    std::shared_ptr<std::pair<int, int>> properPos, //
    FLOAT layoutScale,                              //
    double minWidthDip                              //
)
{
    const bool isVertical = GetConfiguredCandidateWindowLayout() == "vertical";
    if (isVertical && containerSize.second > g_max_vertical_container_height_dip)
    {
        g_max_vertical_container_height_dip = containerSize.second;
    }

    // Clamp against the caret's monitor, not GetForegroundWindow()'s. Word/Excel
    // focus transitions on an extended display can otherwise pull the card onto
    // the wrong screen and clip its left edge at the virtual-desktop seam.
    MonitorCoordinates coordinates = GetMonitorCoordinatesFromPoint(*point);
    FLOAT scale = layoutScale > 0.0f ? layoutScale : GetScaleForPoint(*point);
    if (scale <= 0.0f)
    {
        scale = 1.0f;
    }
    // Design offsets are DIPs so gaps stay visually stable under 150%/200% DPI.
    const int caretGapPx = static_cast<int>(std::lround(3.0 * scale));
    const int edgePadPx = static_cast<int>(std::lround(2.0 * scale));

    properPos->first = point->x;
    properPos->second = point->y + caretGapPx;
    // minWidthDip: first-pass DOM measure can be far too narrow near a screen
    // edge. Flip using at least that floor so the card is not parked at the
    // caret with its real right half hanging off the monitor.
    const double widthDip = (std::max)(containerSize.first, minWidthDip);
    int width = static_cast<int>(std::ceil(widthDip * scale));
    // Decide whether to flip using the tallest vertical list seen so far. This
    // keeps a short list above the caret when a full list would not fit below,
    // avoiding a later below-to-above jump as more candidates appear. Position
    // the flipped window using its *current* height, however, so its lower edge
    // stays next to the current input line instead of preserving empty packing.
    const double decisionHeightDip = isVertical ? g_max_vertical_container_height_dip : containerSize.second;
    const int decisionHeightPx = static_cast<int>(std::ceil(decisionHeightDip * scale));
    const int currentHeightPx = static_cast<int>(std::ceil(containerSize.second * scale));
    if (properPos->first + width > coordinates.right - edgePadPx)
    {
        properPos->first = coordinates.right - width - edgePadPx;
    }
    if (properPos->first < coordinates.left + edgePadPx)
    {
        properPos->first = coordinates.left + edgePadPx;
    }
    if (properPos->second < coordinates.top + edgePadPx)
    {
        properPos->second = coordinates.top + edgePadPx;
    }

    // Decide against the same lower limit every downstream clamp uses. Testing
    // against the bare work-area bottom declared a card "fits below" that the
    // edge pad then pushed back up — straight onto the caret's own text line.
    if (properPos->second + decisionHeightPx > coordinates.bottom - edgePadPx)
    {
        // Point[1] is GetTextExt.bottom (the line's bottom). Sit the opaque card
        // so its bottom meets the line's top — same for short and fully expanded
        // lists. A fixed flipGap left a large hole under short above-caret cards.
        const int lineHeightPx = static_cast<int>(std::lround(24.0 * scale));
        properPos->second = point->y - currentHeightPx - lineHeightPx;
        if (properPos->second < coordinates.top + edgePadPx)
        {
            properPos->second = coordinates.top + edgePadPx;
        }
    }
    return 0;
}

void ResetCandidatePlacementMemory()
{
    g_max_vertical_container_height_dip = ::DEFAULT_WINDOW_HEIGHT_DIP;
}

// hwnd and height are part of the call contract but this placement only clamps the anchor point
// against the monitor rect, which needs the width alone.
int AdjustWndPosition( //
    HWND /*hwnd*/,     //
    int crateX,        //
    int crateY,        //
    int width,         //
    int /*height*/,    //
    int properPos[2]   //
)
{
    properPos[0] = crateX;
    properPos[1] = crateY + 3;
    MonitorCoordinates coordinates = GetMonitorCoordinates();
    if (properPos[0] < coordinates.left)
    {
        properPos[0] = coordinates.left + 2;
    }
    if (properPos[1] < coordinates.top)
    {
        properPos[1] = coordinates.top + 2;
    }
    if (properPos[0] + width > coordinates.right)
    {
        properPos[0] = coordinates.right - width - 2;
    }
    if (properPos[1] + ::DEFAULT_WINDOW_HEIGHT > coordinates.bottom)
    {
        properPos[1] = properPos[1] - ::DEFAULT_WINDOW_HEIGHT - 30 - 2;
    }
    return 0;
}

bool CheckFullscreen(HWND /*hwnd*/)
{
    // 参考实现的 IsActuallyFullscreen 依次排除桌面 / 任务栏 / Alt-Tab 覆盖层、比对 DWM 外框与显示器、
    // 排除最大化、看 WS_CAPTION。macOS 上对应的判断是「前台 app 最前面的普通层窗口铺满整块屏」：
    // 桌面、Dock、菜单栏、调度中心都不在普通层，最大化（缩放）的窗口留出菜单栏不会铺满。
    return msime::mac::IsFrontmostApplicationFullscreen();
}
