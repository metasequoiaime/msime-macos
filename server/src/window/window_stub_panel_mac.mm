// 临时实现（TEMPORARY）——随 window_stub_mac.cpp 一起删除。最简单的候选窗：一行「序号. 候选」。
#include "window/window_stub_panel_mac.h"

#import <AppKit/AppKit.h>

#include <algorithm>

#include "platform/mac/screen_coords.h"
#include "platform/mac/string_convert.h"

namespace
{
NSPanel *g_panel = nil;
NSTextField *g_label = nil;
std::wstring g_text;

void EnsurePanel()
{
    if (g_panel)
        return;
    g_panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 200, 32)
                                         styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                           backing:NSBackingStoreBuffered
                                             defer:YES];
    g_panel.level = NSPopUpMenuWindowLevel;
    g_panel.hidesOnDeactivate = NO;
    g_panel.hasShadow = YES;
    g_panel.backgroundColor = NSColor.windowBackgroundColor;
    g_panel.collectionBehavior =
        NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
    g_label = [NSTextField labelWithString:@""];
    [g_panel.contentView addSubview:g_label];
}

void Place(int x, int y, int invalid_y)
{
    if (!g_panel)
        return;
    const NSSize size = g_panel.frame.size;
    if (y == invalid_y)
    {
        // 宿主没给出光标：贴主屏左上角（参考实现的角落兜底）。
        x = 2;
        y = 30;
    }
    const msime::mac::ScreenRect work = msime::mac::WorkAreaForPoint(x, y);
    const double left = std::clamp<double>(x, work.x, std::max(work.x, work.x + work.width - size.width));
    double top = y + 4;
    if (top + size.height > work.y + work.height)
        top = std::max(work.y, y - size.height - 28);
    const msime::mac::ScreenRect cocoa = msime::mac::ToCocoaRect({left, top, size.width, size.height});
    [g_panel setFrameOrigin:NSMakePoint(cocoa.x, cocoa.y)];
}
} // namespace

namespace WindowStubPanel
{
void Show(const std::vector<std::wstring> &words, int selected, int x, int y, int invalid_y)
{
    EnsurePanel();
    NSMutableAttributedString *text = [[NSMutableAttributedString alloc] init];
    NSFont *font = [NSFont systemFontOfSize:16];
    NSDictionary *normal = @{NSFontAttributeName : font, NSForegroundColorAttributeName : NSColor.labelColor};
    NSDictionary *highlighted = @{
        NSFontAttributeName : font,
        NSForegroundColorAttributeName : NSColor.whiteColor,
        NSBackgroundColorAttributeName : NSColor.controlAccentColor
    };
    g_text.clear();
    for (size_t i = 0; i < words.size(); ++i)
    {
        const std::wstring entry = std::to_wstring(i + 1) + L". " + words[i];
        g_text += (i ? L"  " : L"") + entry;
        NSString *item = [NSString stringWithUTF8String:msime::text::WideToUtf8(entry).c_str()];
        [text appendAttributedString:[[NSAttributedString alloc]
                                         initWithString:item
                                             attributes:static_cast<int>(i) == selected ? highlighted : normal]];
        if (i + 1 < words.size())
            [text appendAttributedString:[[NSAttributedString alloc] initWithString:@"  " attributes:normal]];
    }
    g_label.attributedStringValue = text;
    [g_label sizeToFit];
    const NSSize labelSize = g_label.frame.size;
    [g_panel setContentSize:NSMakeSize(labelSize.width + 16, labelSize.height + 12)];
    g_label.frameOrigin = NSMakePoint(8, 6);
    Place(x, y, invalid_y);
    [g_panel orderFrontRegardless];
}

void Move(int x, int y, int invalid_y)
{
    Place(x, y, invalid_y);
}

void Hide()
{
    if (g_panel)
        [g_panel orderOut:nil];
}

void Destroy()
{
    Hide();
    g_panel = nil;
    g_label = nil;
}

bool IsVisible()
{
    return g_panel && g_panel.visible;
}

std::wstring Text()
{
    return g_text;
}
} // namespace WindowStubPanel
