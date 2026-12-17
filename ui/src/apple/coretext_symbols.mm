// 虚拟图标字体 "Segoe Fluent Icons" / "Segoe MDL2 Assets"：常用码位映射到 SF Symbols，渲染成灰度遮罩，
// 由排版按文字颜色着色。没有映射的码位报告为缺字（Fonts.h 的 ResolveIconGlyph 会退回文字标签）。
// 这个文件不包含 winshim / compat 头：AppKit 经 CoreServices 引入的 MDImporter.h 依赖 CFPlugInCOM.h 的 COM
// 定义，和 winshim 冲突；全局的 -D__COREFOUNDATION_CFPLUGINCOM__ 在这里撤掉，让 AppKit 正常展开。
// 对外的两个函数声明在 coretext_internal.h（UINT32 即 std::uint32_t），这里按同样的签名定义。
#undef __COREFOUNDATION_CFPLUGINCOM__
#import <AppKit/AppKit.h>

#include <cstdint>

using UINT32 = std::uint32_t;

namespace msimeui::apple::coretext
{
bool IconHasCodepoint(UINT32 codepoint);
CGImageRef IconMask(UINT32 codepoint, int emPixels);
} // namespace msimeui::apple::coretext

#include <cmath>
#include <map>
#include <mutex>

namespace msimeui::apple::coretext
{
namespace
{
struct SymbolEntry
{
    UINT32 codepoint;
    const char *symbol;
};

// Segoe Fluent Icons / MDL2 码位 → SF Symbols 名称（只收录本仓界面实际用到或常见的图标）。
constexpr SymbolEntry kSymbols[] = {
    {0xE70D, "chevron.down"},
    {0xE70E, "chevron.up"},
    {0xE76B, "chevron.left"},
    {0xE76C, "chevron.right"},
    {0xE710, "plus"},
    {0xE711, "xmark"},
    {0xE713, "gearshape"},
    {0xE715, "envelope"},
    {0xE716, "person.2"},
    {0xE71D, "list.bullet"},
    {0xE721, "magnifyingglass"},
    {0xE72A, "arrow.right"},
    {0xE72B, "arrow.left"},
    {0xE72C, "arrow.clockwise"},
    {0xE734, "star"},
    {0xE735, "star.fill"},
    {0xE738, "minus"},
    {0xE73E, "checkmark"},
    {0xE74D, "trash"},
    {0xE74E, "square.and.arrow.down"},
    {0xE765, "keyboard"},
    {0xE76E, "face.smiling"},
    {0xE77F, "clipboard"},
    {0xE7E8, "power"},
    {0xE80F, "house"},
    {0xE81C, "clock.arrow.circlepath"},
    {0xE823, "clock"},
    {0xE894, "xmark"},
    {0xE8BB, "xmark"},
    {0xE8C8, "doc.on.doc"},
    {0xE8E5, "folder"},
    {0xE916, "stopwatch"},
    {0xE921, "minus"},
    {0xE922, "square"},
    {0xE923, "square.on.square"},
    {0xE946, "info.circle"},
    {0xE9CE, "questionmark.circle"},
    {0xEA3A, "circle.fill"},
    {0xED59, "character.bubble"},
    {0xED5F, "pencil.tip"},
    {0xEDA3, "eye"},
    {0xEE56, "pencil.tip"},
    {0xEE65, "pencil.and.scribble"},
    {0xF4A9, "photo.on.rectangle"},
    {0xF4AA, "seal"},
    {0xF6B8, "clock"},
    {0xF6BA, "number"},
    {0xE720, "mic"},
    {0xE7BA, "exclamationmark.triangle"},
    {0xE77B, "person.crop.circle"},
    {0xE8D4, "arrow.right.arrow.left"},
};

const char *SymbolName(UINT32 codepoint)
{
    for (const SymbolEntry &entry : kSymbols)
        if (entry.codepoint == codepoint)
            return entry.symbol;
    return nullptr;
}

NSImage *SymbolImage(UINT32 codepoint, CGFloat pointSize)
{
    const char *name = SymbolName(codepoint);
    if (!name)
        return nil;
    NSImage *image = [NSImage imageWithSystemSymbolName:[NSString stringWithUTF8String:name]
                               accessibilityDescription:nil];
    if (!image)
        return nil;
    NSImageSymbolConfiguration *config = [NSImageSymbolConfiguration configurationWithPointSize:pointSize
                                                                                         weight:NSFontWeightLight];
    // 单色模板渲染。注意 macOS 26 的 face.smiling / smiley 是实心圆加镂空五官（没有线稿版本），
    // 所以表情图标是实心的，和 Segoe Fluent Icons 的线稿略有不同。
    if (@available(macOS 12.0, *))
        config = [config configurationByApplyingConfiguration:[NSImageSymbolConfiguration
                                                                  configurationPreferringMonochrome]];
    return [image imageWithSymbolConfiguration:config];
}

std::mutex &SymbolMutex()
{
    static std::mutex mutex;
    return mutex;
}
} // namespace

bool IconHasCodepoint(UINT32 codepoint)
{
    static std::map<UINT32, bool> cache;
    std::lock_guard<std::mutex> lock(SymbolMutex());
    auto found = cache.find(codepoint);
    if (found != cache.end())
        return found->second;
    bool has = false;
    @autoreleasepool
    {
        has = SymbolImage(codepoint, 16.0) != nil;
    }
    cache.emplace(codepoint, has);
    return has;
}

CGImageRef IconMask(UINT32 codepoint, int emPixels)
{
    if (emPixels <= 0)
        return nullptr;
    emPixels = std::min(emPixels, 1024);
    static std::map<std::pair<UINT32, int>, CGImageRef> cache;
    std::lock_guard<std::mutex> lock(SymbolMutex());
    auto found = cache.find({codepoint, emPixels});
    if (found != cache.end())
        return found->second;

    CGImageRef result = nullptr;
    @autoreleasepool
    {
        // 符号按 em 方框的 86% 等比放进去，居中。
        NSImage *image = SymbolImage(codepoint, emPixels * 0.8);
        if (image && image.size.width > 0 && image.size.height > 0)
        {
            const CGFloat box = emPixels * 0.86;
            const CGFloat fit = std::min(box / image.size.width, box / image.size.height);
            const CGFloat w = image.size.width * fit;
            const CGFloat h = image.size.height * fit;
            // 先把模板符号画进 RGBA 位图（AppKit 按黑色 + alpha 画模板图），再取 alpha 当遮罩：白 = 覆盖。
            const size_t side = static_cast<size_t>(emPixels);
            CGColorSpaceRef rgb = CGColorSpaceCreateDeviceRGB();
            CGContextRef canvas = CGBitmapContextCreate(nullptr, side, side, 8, side * 4, rgb,
                                                        kCGImageAlphaPremultipliedLast);
            CGColorSpaceRelease(rgb);
            CFMutableDataRef data = CFDataCreateMutable(nullptr, static_cast<CFIndex>(side * side));
            CFDataSetLength(data, static_cast<CFIndex>(side * side));
            if (canvas)
            {
                NSGraphicsContext *graphics = [NSGraphicsContext graphicsContextWithCGContext:canvas flipped:NO];
                [NSGraphicsContext saveGraphicsState];
                NSGraphicsContext.currentContext = graphics;
                graphics.imageInterpolation = NSImageInterpolationHigh;
                [image drawInRect:NSMakeRect((emPixels - w) * 0.5, (emPixels - h) * 0.5, w, h)
                         fromRect:NSZeroRect
                        operation:NSCompositingOperationSourceOver
                         fraction:1.0];
                [NSGraphicsContext restoreGraphicsState];
                CGContextFlush(canvas);
                const auto *pixels = static_cast<const uint8_t *>(CGBitmapContextGetData(canvas));
                const size_t stride = CGBitmapContextGetBytesPerRow(canvas);
                UInt8 *out = CFDataGetMutableBytePtr(data);
                for (size_t y = 0; y < side; ++y)
                    for (size_t x = 0; x < side; ++x)
                        out[y * side + x] = pixels[y * stride + x * 4 + 3];
                CGContextRelease(canvas);
                CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
                CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
                result = CGImageCreate(side, side, 8, 8, side, gray, kCGImageAlphaNone, provider, nullptr, false,
                                       kCGRenderingIntentDefault);
                CGDataProviderRelease(provider);
                CGColorSpaceRelease(gray);
            }
            CFRelease(data);
        }
    }
    cache.emplace(std::make_pair(codepoint, emPixels), result);
    return result;
}
} // namespace msimeui::apple::coretext
