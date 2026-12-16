#pragma once

// Apple 图形层（ui/src/apple）各部分之间的内部接口（不对外）。Quartz 渲染目标通过这里调用文字排版、SVG 和宿主窗口。
//
// 所有绘制函数都在调用方已经设置好的 CGContext 上画：当前 CTM 把 DIP（左上原点、Y 向下）映射到
// 设备像素，已经包含了渲染目标的 Quartz 变换。
#include "msimeui/apple/QuartzGraphics.h"
#include "msimeui/apple/CoreTextLayout.h"
#include "msimeui/apple/ImageIODecoding.h"

#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#include <string>

namespace msimeui::apple
{
// ---- 颜色 -------------------------------------------------------------------------------------
// sRGB 色彩空间（进程内共享，不要释放）。Quartz 的颜色都按 sRGB 解释。
CGColorSpaceRef SrgbColorSpace();
// 画刷（或 CoreText 的 drawing effect）对应的纯色，已乘上画刷的不透明度。不是纯色画刷时返回 false。
bool BrushSolidColor(IUnknown *brushOrEffect, QUARTZ_COLOR_F *color);

// ---- 文字（coretext_*.cpp 实现） ----------------------------------------------------------------
struct TextDrawOptions
{
    // 没有 drawing effect 的文字用这个颜色（已乘画刷不透明度）。
    QUARTZ_COLOR_F defaultColor = {0.0f, 0.0f, 0.0f, 1.0f};
    // QUARTZ_DRAW_TEXT_OPTIONS_CLIP：裁到布局框（maxWidth × maxHeight）。
    bool clip = false;
    // QUARTZ_TEXT_ANTIALIAS_MODE_ALIASED 时为 false。
    bool antialias = true;
};
// 在 (originX, originY)（布局框左上角）画 layout。layout 必须是 compat 自己创建的对象。
void DrawTextLayout(CoreTextLayout *layout, CGContextRef context, FLOAT originX, FLOAT originY,
                    const TextDrawOptions &options);
// 共享的 CoreText 工厂（Quartz 的 DrawText 内部建布局用），不增加引用计数。
CoreTextFactory *SharedCoreTextFactory();

// ---- SVG（svg.cpp 实现） ----------------------------------------------------------------------
HRESULT CreateSvgDocument(QuartzFactory *factory, IStream *inputXmlStream, QUARTZ_SIZE_F viewportSize,
                          QuartzSvgDocument **document);
// 按文档的视口把 SVG 画在当前 CTM 下 (0,0)–(viewport) 的区域内。
void DrawSvgDocument(QuartzSvgDocument *document, CGContextRef context);

// ---- 位图（quartz_resources.cpp 实现） --------------------------------------------------------------
// compat 的 QuartzBitmap 对应的 CGImage（+0，位图对象持有）。不是 compat 位图时返回 nullptr。
CGImageRef BitmapCGImage(QuartzBitmap *bitmap);

// ---- 宿主窗口（ui/src/mac/HostWindow.mm 实现） ------------------------------------------------
struct HostSurface
{
    // 只在该窗口 WM_PAINT 期间非空：AppKit 给 drawRect: 的上下文，CTM 已是左上原点、单位 point。
    CGContextRef paintContext = nullptr;
    // 客户区大小（point）
    double width = 0.0;
    double height = 0.0;
    // 设备像素 / point
    double backingScale = 1.0;
};
bool GetHostSurface(HWND hwnd, HostSurface *surface);
// 窗口区域（SetWindowRgn）裁剪：paintContext 上已经裁好，这里不需要再处理。
} // namespace msimeui::apple
