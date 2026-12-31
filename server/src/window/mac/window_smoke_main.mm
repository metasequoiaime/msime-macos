// msime_window_smoke：在一个独立的 NSApplication 里建出 server 的四个小窗口，喂一页候选，走真实的窗口过程
// （WM_SHOW_MAIN_WINDOW → CandidatePresenter → drawRect:），检查「已绘制回声」，并把候选窗、悬浮工具栏、
// 托盘菜单与光标状态提示渲染成 PNG（msimeui::mac::SnapshotHostWindow，不需要屏幕录制权限）。
//
//   msime_window_smoke <输出目录> [停留秒数]
//
// 建议用 METASEQUOIA_IME_CONFIG_DIR 指向临时目录，免得动到真实配置。
#define BOOL MSIME_WIN_BOOL
#include <windows.h>
#undef BOOL

#import <AppKit/AppKit.h>

#define BOOL MSIME_WIN_BOOL
#include "config/ime_config.h"
#include "engine/common/helpcode_utils.h"
#include "engine/core/data_path.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include "global/globals.h"
#include "ipc/ipc.h"
#include "ipc/inproc_transport.h"
#include "utils/common_utils.h"
#include "utils/window_utils.h"
#include "msimeui/mac/HostWindow.h"
#include "window/caret_state_indicator.h"
#include "window/window_bridge_mac.h"
#undef BOOL

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

namespace
{
void Pump(double seconds)
{
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
}

bool CheckToolbarEdgeDrag(HWND hwnd)
{
    NSWindow *window = (__bridge NSWindow *)msimeui::mac::GetNSWindow(hwnd);
    NSView *view = (__bridge NSView *)msimeui::mac::GetNSView(hwnd);
    if (!view || window.movable || !(window.collectionBehavior & NSWindowCollectionBehaviorFullScreenDisallowsTiling))
        return false;
    const NSSize size = window.frame.size;
    const NSRect screen = NSScreen.screens.firstObject.frame;
    const NSRect work = NSScreen.screens.firstObject.visibleFrame;
    RECT frame{};
    GetWindowRect(hwnd, &frame);
    NSPoint grip = NSZeroPoint;
    for (int y = 0; y < size.height && grip.x == 0; ++y)
        for (int x = 4; x < size.width; ++x)
            if (SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(frame.left + x, frame.top + y)) == HTCAPTION)
            {
                grip = NSMakePoint(x, size.height - y);
                break;
            }
    if (grip.x == 0)
    {
        std::printf("toolbar drag area missing\n");
        return false;
    }
    auto mouse = [&](NSEventType type, NSPoint location) {
        return [NSEvent mouseEventWithType:type location:location modifierFlags:0
                                 timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:window.windowNumber
                                   context:nil eventNumber:1 clickCount:1 pressure:1];
    };
    [view mouseDown:mouse(NSEventTypeLeftMouseDown, grip)];
    if (!IsWindowInMoveSizeLoop(hwnd))
    {
        std::printf("toolbar drag did not start at %.0f,%.0f\n", grip.x, grip.y);
        return false;
    }
    // Touch both sides without releasing. The panel must not snap, resize or end the drag.
    bool tracked = true;
    for (CGFloat x : {NSMinX(screen), NSMaxX(screen) - 1})
    {
        const NSPoint side = NSMakePoint(x, NSMidY(screen));
        [view mouseDragged:mouse(NSEventTypeLeftMouseDragged, [window convertPointFromScreen:side])];
        Pump(0.25);
        const NSPoint actual = [window convertPointToScreen:grip];
        tracked &= IsWindowInMoveSizeLoop(hwnd) && NSEqualSizes(window.frame.size, size) &&
                   std::abs(actual.x - x) <= 1 && std::abs(actual.y - side.y) <= 1;
    }
    // Hold at the top edge longer than the move debounce, then release. The visible
    // bar may clear the menu bar but must stay horizontally under the pointer.
    const NSPoint edge = NSMakePoint(NSMidX(screen), NSMaxY(screen) - 1);
    [view mouseDragged:mouse(NSEventTypeLeftMouseDragged, [window convertPointFromScreen:edge])];
    Pump(0.3);
    const NSPoint held = [window convertPointToScreen:grip];
    [view mouseUp:mouse(NSEventTypeLeftMouseUp, [window convertPointFromScreen:edge])];
    Pump(0.3);
    const NSPoint end = [window convertPointToScreen:grip];
    std::printf("toolbar edge drag: held=(%.0f,%.0f) released=(%.0f,%.0f)\n", held.x, held.y, end.x, end.y);
    // Drop it onto the bottom edge: it comes to rest one point below visibleFrame when the Dock is there.
    const NSPoint low = NSMakePoint(NSMidX(screen), NSMinY(screen) + 1);
    [view mouseDown:mouse(NSEventTypeLeftMouseDown, grip)];
    [view mouseDragged:mouse(NSEventTypeLeftMouseDragged, [window convertPointFromScreen:low])];
    [view mouseUp:mouse(NSEventTypeLeftMouseUp, [window convertPointFromScreen:low])];
    Pump(0.3);
    const CGFloat rest = NSMinY(window.frame) - NSMinY(work);
    const bool docked = NSMinY(work) > NSMinY(screen) ? rest == -1 : rest == 0;
    std::printf("toolbar bottom edge: rest=%.1f\n", rest);
    return docked && tracked && !IsWindowInMoveSizeLoop(hwnd) && NSEqualSizes(window.frame.size, size) &&
           std::abs(held.x - edge.x) <= 1 && std::abs(held.y - edge.y) <= 1 &&
           std::abs(end.x - edge.x) <= 1 && std::abs(end.y - NSMaxY(work)) <= size.height;
}

// 逐点问 WindowServer 这里的鼠标按下会落到哪个窗口：全透明的像素必须穿透，其余必须归这个窗口。
bool CheckClickThrough(HWND hwnd, const char *name, bool expectHoles)
{
    NSWindow *window = (__bridge NSWindow *)msimeui::mac::GetNSWindow(hwnd);
    NSView *view = window.contentView;
    const NSSize size = view.bounds.size;
    NSBitmapImageRep *rep = nil;
    auto capture = [&] {
        rep = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
        [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
    };
    enum class Pixels { Clear, Solid, Edge };
    auto pixelsAt = [&](int x, int y) {
        // 系统毛玻璃 / 液态玻璃不在截图里，但它盖住的地方接收鼠标；边缘和圆角不查。
        for (NSView *child in view.subviews)
        {
            const NSPoint at = NSMakePoint(x, size.height - y);
            const bool glass = [child isKindOfClass:NSClassFromString(@"NSGlassEffectView")];
            if ((!glass && ![child isKindOfClass:NSVisualEffectView.class]) || child.hidden)
                continue;
            const CGFloat inset =
                (glass ? [[child valueForKey:@"cornerRadius"] doubleValue] : child.layer.cornerRadius) + 2;
            if (NSPointInRect(at, NSInsetRect(child.frame, inset, 2)) ||
                NSPointInRect(at, NSInsetRect(child.frame, 2, inset)))
                return Pixels::Solid;
            if (NSPointInRect(at, NSInsetRect(child.frame, -2, -2)))
                return Pixels::Edge;
        }
        // 周围 1 point 内的每个物理像素都看，细线条不会漏掉。
        const NSInteger scale = std::lround(rep.pixelsWide / size.width);
        bool solid = false, clear = false;
        for (NSInteger py = (y - 1) * scale; py < (y + 2) * scale; ++py)
            for (NSInteger px = (x - 1) * scale; px < (x + 2) * scale; ++px)
                ([rep colorAtX:px y:py].alphaComponent > 0 ? solid : clear) = true;
        return solid && clear ? Pixels::Edge : solid ? Pixels::Solid : Pixels::Clear;
    };
    auto takes = [&](int x, int y) {
        const NSPoint at = [window convertPointToScreen:NSMakePoint(x + 0.5, size.height - y - 0.5)];
        return [NSWindow windowNumberAtPoint:at belowWindowWithWindowNumber:0] == window.windowNumber;
    };
    capture();
    int through = 0, taken = 0, wrong = 0;
    for (int y = 2; y < size.height - 2; y += 4)
        for (int x = 2; x < size.width - 2; x += 4)
        {
            // 贴边时伸出屏幕的部分点不到。
            const NSPoint at = [window convertPointToScreen:NSMakePoint(x + 0.5, size.height - y - 0.5)];
            if (!NSPointInRect(at, NSInsetRect(window.screen.frame, 2, 2)))
                continue;
            // 边界上的取整差异不算：周围一圈都透明或都不透明的点才查。
            Pixels pixels = pixelsAt(x, y);
            if (pixels == Pixels::Edge)
                continue;
            const bool hit = takes(x, y);
            ++(hit ? taken : through);
            bool match = hit == (pixels == Pixels::Solid);
            // 动图在取样期间会换帧：对不上时重新取当前帧再比，一直对不上才算错。
            for (int retry = 0; !match && retry < 10; ++retry)
            {
                Pump(0.05);
                capture();
                pixels = pixelsAt(x, y);
                match = pixels == Pixels::Edge || takes(x, y) == (pixels == Pixels::Solid);
            }
            if (!match && ++wrong <= 8)
                std::printf("  mismatch at %d,%d takes=%d\n", x, y, takes(x, y) ? 1 : 0);
        }
    std::printf("%s click-through: taken=%d through=%d wrong=%d\n", name, taken, through, wrong);
    return wrong == 0 && taken > 0 && (!expectHoles || through > 0);
}

// 阴影画在伴随窗口里：看得见、不接收鼠标，跟着宿主窗口移动和隐藏。
bool CheckShadowWindow(HWND hwnd, const char *name)
{
    NSWindow *window = (__bridge NSWindow *)msimeui::mac::GetNSWindow(hwnd);
    NSWindow *shadow = window.childWindows.firstObject;
    if (!shadow || !shadow.isVisible || !shadow.ignoresMouseEvents || !NSContainsRect(shadow.frame, window.frame))
    {
        std::printf("%s shadow: missing or misplaced\n", name);
        return false;
    }
    NSView *view = shadow.contentView;
    NSBitmapImageRep *rep = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
    [view cacheDisplayInRect:view.bounds toBitmapImageRep:rep];
    int drawn = 0, blocked = 0;
    const NSInteger scale = std::lround(rep.pixelsWide / view.bounds.size.width);
    for (int y = 2; y < view.bounds.size.height; y += 4)
        for (int x = 2; x < view.bounds.size.width; x += 4)
        {
            if ([rep colorAtX:x * scale y:y * scale].alphaComponent <= 0)
                continue;
            ++drawn;
            const NSPoint at =
                [shadow convertPointToScreen:NSMakePoint(x + 0.5, view.bounds.size.height - y - 0.5)];
            blocked += [NSWindow windowNumberAtPoint:at belowWindowWithWindowNumber:0] == shadow.windowNumber;
        }
    const NSRect frame = window.frame;
    const auto aligned = [&, dx = shadow.frame.origin.x - frame.origin.x, dy = shadow.frame.origin.y - frame.origin.y] {
        return shadow.frame.origin.x - window.frame.origin.x == dx && shadow.frame.origin.y - window.frame.origin.y == dy;
    };
    [window setFrameOrigin:NSMakePoint(frame.origin.x - 30, frame.origin.y + 20)];
    const bool followed = aligned();
    [window setFrameOrigin:frame.origin];
    ShowWindow(hwnd, SW_HIDE);
    const bool hidden = !shadow.isVisible;
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    const bool shown = shadow.isVisible && aligned();
    std::printf("%s shadow: drawn=%d blocked=%d followed=%d hidden=%d shown=%d\n", name, drawn, blocked, followed, hidden,
                shown);
    return drawn > 0 && blocked == 0 && followed && hidden && shown;
}

bool Snapshot(HWND hwnd, const std::string &path)
{
    const bool ok = hwnd && msimeui::mac::SnapshotHostWindow(hwnd, path.c_str());
    RECT rect{};
    GetWindowRect(hwnd, &rect);
    std::printf("%s %s rect=(%d,%d %dx%d) visible=%d\n", ok ? "wrote" : "FAILED", path.c_str(), rect.left, rect.top,
                rect.right - rect.left, rect.bottom - rect.top, IsWindowVisible(hwnd) ? 1 : 0);
    return ok;
}
} // namespace

int main(int argc, char **argv)
{
    @autoreleasepool
    {
        const std::string out = argc > 1 ? argv[1] : "/tmp";
        const double linger = argc > 2 ? std::atof(argv[2]) : 0.5;
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp finishLaunching];

        InitImeConfig();
        if (!CreateImeWindows())
        {
            std::printf("CreateImeWindows failed\n");
            return 1;
        }
        Pump(0.3);

        auto page = std::make_shared<Global::CandidatePageSnapshot>();
        const char *words[] = {"你好", "拟好", "你号", "泥壕", "倪浩", "你", "尼", "妮"};
        for (const char *word : words)
        {
            CandidateViewItem view;
            view.text = word;
            page->page_views.push_back(view);
            page->page_words.push_back(string_to_wstring(word));
        }
        page->page_count = 3;
        page->page_item_count = static_cast<int>(page->page_views.size());
        page->has_next_page = true;
        page->generation = 42;
        Global::PublishCandidatePageSnapshot(page);
        Global::Point[0] = 400;
        Global::Point[1] = 300;

        // 与 ipc 一样经接缝投递（任意线程可调），在主线程上执行。
        ImeWindowPostMessage(::global_hwnd, WM_SHOW_MAIN_WINDOW, 0, 0);
        Pump(0.3);
        const std::uint64_t echoed = Global::rendered_candidate_page_generation.load();
        std::printf("candidate shown=%d rendered_generation=%llu (expected 42)\n", ::is_global_wnd_cand_shown ? 1 : 0,
                    static_cast<unsigned long long>(echoed));
        bool ok = echoed == 42 && ::is_global_wnd_cand_shown;
        ok &= Snapshot(::global_hwnd, out + "/candidate.png");
        auto annotated = std::make_shared<Global::CandidatePageSnapshot>(*page);
        const auto codes = HelpcodeUtils::load_helpcode_keymap(metasequoia::data_directory(), "lantian");
        for (auto &view : annotated->page_views)
            view.annotation = HelpcodeUtils::compute_helpcodes(view.text, false, codes.get());
        annotated->generation = 43;
        Global::PublishCandidatePageSnapshot(annotated);
        ImeWindowPostMessage(::global_hwnd, WM_SHOW_MAIN_WINDOW, 0, 0);
        Pump(0.3);
        ok &= Global::rendered_candidate_page_generation.load() == 43;
        ok &= Snapshot(::global_hwnd, out + "/candidate-helpcode.png");
        ok &= CheckClickThrough(::global_hwnd, "candidate", true);
        ok &= CheckShadowWindow(::global_hwnd, "candidate");

        // The toolbar also checks whether the foreground IMK client is connected.
        constexpr std::uint64_t client = 1;
        const auto registration = RegisterMainPipeClient(client);
        FanyImeInproc::SetForegroundClient(client);
        ok &= registration != 0 && IsForegroundInputThreadConnectedPipeClient();
        ImeWindowPostMessage(::global_hwnd, WM_IMEACTIVATE, 0, 0);
        Pump(0.5);
        ok &= Snapshot(::global_hwnd_ftb, out + "/toolbar.png");
        if (GetConfiguredFloatingToolbarEnabled() && !CheckFullscreen(nullptr))
            ok &= IsWindowVisible(::global_hwnd_ftb) != FALSE;

        ok &= CheckClickThrough(::global_hwnd_ftb, "toolbar", false);
        if (GetConfiguredFloatingToolbarShadow())
            ok &= CheckShadowWindow(::global_hwnd_ftb, "toolbar");
        ok &= CheckToolbarEdgeDrag(::global_hwnd_ftb);
        // Simulate a user drag, then force a full deactivate/reactivate layout.
        const auto work = GetMainMonitorCoordinates();
        const int x = work.left + 90, y = work.top + 110;
        SetWindowPos(::global_hwnd_ftb, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        ImeWindowPostMessage(::global_hwnd, WM_IMEDEACTIVATE, 0, 0);
        Pump(0.15);
        ImeWindowPostMessage(::global_hwnd, WM_IMEACTIVATE, 0, 0);
        Pump(0.3);
        RECT restored{};
        ok &= GetWindowRect(::global_hwnd_ftb, &restored) && restored.left == x && restored.top == y;
        std::printf("toolbar after reactivation: (%d,%d), expected (%d,%d)\n", restored.left, restored.top, x, y);

        // 托盘菜单：语言栏右键（图标矩形随消息转交）。
        auto *icon = new RECT{900, 600, 920, 620};
        ImeWindowPostMessage(::global_hwnd_menu, WM_LANGBAR_RIGHTCLICK, 0, reinterpret_cast<LPARAM>(icon));
        Pump(0.3);
        ok &= Snapshot(::global_hwnd_menu, out + "/menu.png");
        ok &= CheckClickThrough(::global_hwnd_menu, "menu", true);

        // 光标状态提示。
        auto *request = new CaretStateIndicator::ShowRequest{};
        request->badge.text = L"中";
        request->caret = POINT{400, 500};
        ImeWindowPostMessage(::global_hwnd_caret_state, WM_SHOW_CARET_STATE, 0, reinterpret_cast<LPARAM>(request));
        Pump(0.2);
        Snapshot(::global_hwnd_caret_state, out + "/caret_state.png");

        Pump(linger);
        ImeWindowPostMessage(::global_hwnd, WM_HIDE_MAIN_WINDOW, 0, 0);
        Pump(0.1);
        std::printf("candidate hidden=%d\n", ::is_global_wnd_cand_shown ? 0 : 1);
        ok &= !::is_global_wnd_cand_shown;
        FanyImeInproc::SetForegroundClient(0);
        UnregisterPipeClientHandle(client, FanyImePipeRole::Main, registration);
        ImeWindowPostMessage(::global_hwnd, WM_IMEDEACTIVATE, 0, 0);
        Pump(0.2);
        ok &= !IsWindowVisible(::global_hwnd_ftb);
        DestroyImeWindows();
        std::printf("%s\n", ok ? "PASS" : "FAIL");
        return ok ? 0 : 1;
    }
}
