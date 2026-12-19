// Input-mode TIFF icons: HIToolbox uses the alpha mask of each 16-point
// representation, and it resolves the representation's point size from the DPI
// tags. Apple's own mode icons (SCIM pinyin.tiff) carry explicit 72/144 DPI on
// every representation; without them the mode-switch popup near the caret
// draws a blank well. NSBitmapImageRep's TIFF writer drops the DPI tags
// whenever rep.size already equals the 72dpi default, so the file is assembled
// through CGImageDestination with explicit kCGImagePropertyDPIWidth/Height
// instead: 16px at 72dpi, 32px at 144dpi, both 16 points.
//
// Straight alpha is equally required: CoreUI extracts the capsule's template
// mask from the icon, and an ExtraSamples=1 (premultiplied) TIFF renders as
// nothing. ImageIO's TIFF writer always emits ExtraSamples=1, so the pixel
// data is un-premultiplied first and the tag is patched to 2 (unassociated),
// matching pinyin.tiff byte-for-byte in structure (LZW, RGBA, big-endian).
//
// Chinese.tiff / English.tiff are the 中/英 glyphs used as AlternateMenuIcon
// for the mode-switch capsule and PaletteIcon; Logo.tiff keeps the
// msime-windows artwork (server/assets/settings/msime.png) in full color for
// the status bar and System Settings, so TISIconIsTemplate stays unset.
#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>
#include <algorithm>
#include <initializer_list>
#include <vector>

namespace
{
// TIFF tag 338 value: associated (premultiplied) alpha 1 -> unassociated 2.
// Walks the big-endian IFD chain and rewrites every ExtraSamples entry.
void PatchExtraSamplesToUnassociated(std::vector<std::uint8_t> &tiff)
{
    if (tiff.size() < 8 || tiff[0] != 'M' || tiff[1] != 'M')
        return;
    const auto be16 = [&tiff](size_t at) {
        return static_cast<std::uint16_t>((tiff[at] << 8) | tiff[at + 1]);
    };
    const auto be32 = [&tiff](size_t at) {
        return (static_cast<std::uint32_t>(tiff[at]) << 24) | (static_cast<std::uint32_t>(tiff[at + 1]) << 16) |
               (static_cast<std::uint32_t>(tiff[at + 2]) << 8) | tiff[at + 3];
    };
    std::uint32_t offset = be32(4);
    while (offset != 0 && offset + 2 <= tiff.size())
    {
        const std::uint16_t count = be16(offset);
        const size_t entries = offset + 2;
        if (entries + static_cast<size_t>(count) * 12 + 4 > tiff.size())
            return;
        for (std::uint16_t i = 0; i < count; ++i)
        {
            const size_t entry = entries + static_cast<size_t>(i) * 12;
            if (be16(entry) == 338)
            {
                tiff[entry + 8] = 0;
                tiff[entry + 9] = 2;
            }
        }
        offset = be32(entries + static_cast<size_t>(count) * 12);
    }
}
} // namespace

static bool WriteMultiRepTIFF(NSArray<NSBitmapImageRep *> *reps, NSString *path)
{
    NSMutableData *tiff = [NSMutableData data];
    CGImageDestinationRef destination =
        CGImageDestinationCreateWithData((__bridge CFMutableDataRef)tiff, CFSTR("public.tiff"), reps.count, nullptr);
    if (!destination)
        return false;
    for (NSBitmapImageRep *rep in reps)
    {
        const NSInteger pixels = rep.pixelsWide;
        const CGFloat dpi = pixels == 16 ? 72.0 : 144.0;
        // Un-premultiply: the bitmap context drew kCGImageAlphaPremultipliedLast
        // data; straight alpha is declared instead, so rgb must be divided out.
        const NSInteger stride = rep.bytesPerRow;
        std::uint8_t *bits = rep.bitmapData;
        for (NSInteger y = 0; y < pixels; ++y)
            for (NSInteger x = 0; x < pixels; ++x)
            {
                std::uint8_t *px = bits + y * stride + x * 4;
                const std::uint8_t alpha = px[3];
                if (alpha == 0)
                    px[0] = px[1] = px[2] = 0;
                else if (alpha != 255)
                {
                    px[0] = static_cast<std::uint8_t>(std::min<NSInteger>(255, (255 * px[0]) / alpha));
                    px[1] = static_cast<std::uint8_t>(std::min<NSInteger>(255, (255 * px[1]) / alpha));
                    px[2] = static_cast<std::uint8_t>(std::min<NSInteger>(255, (255 * px[2]) / alpha));
                }
            }
        NSData *data = [NSData dataWithBytes:bits length:stride * pixels];
        CGDataProviderRef provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
        CGImageRef image = CGImageCreate(pixels, pixels, 8, 32, stride, rep.colorSpace.CGColorSpace,
                                         kCGBitmapByteOrder32Big | kCGImageAlphaLast, provider, nullptr, NO,
                                         kCGRenderingIntentDefault);
        CGDataProviderRelease(provider);
        if (!image)
            continue;
        NSDictionary *properties = @{(__bridge NSString *)kCGImagePropertyDPIWidth: @(dpi),
                                     (__bridge NSString *)kCGImagePropertyDPIHeight: @(dpi),
                                     (__bridge NSString *)kCGImagePropertyTIFFCompression: @5};
        CGImageDestinationAddImage(destination, image, (__bridge CFDictionaryRef)properties);
        CGImageRelease(image);
    }
    const bool finalized = CGImageDestinationFinalize(destination);
    CFRelease(destination);
    if (!finalized)
        return false;
    std::vector<std::uint8_t> bytes(tiff.length);
    [tiff getBytes:bytes.data() length:bytes.size()];
    PatchExtraSamplesToUnassociated(bytes);
    return [[NSData dataWithBytes:bytes.data() length:bytes.size()] writeToFile:path atomically:YES];
}

static bool Render(NSString *glyph, NSString *path)
{
    NSMutableArray<NSBitmapImageRep *> *reps = [NSMutableArray array];
    for (NSInteger pixels : {16, 32})
    {
        NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:pixels
            pixelsHigh:pixels bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
            colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
        NSFont *font = [NSFont fontWithName:@"PingFangSC-Semibold" size:pixels * 0.96];
        if (!font)
            font = [NSFont systemFontOfSize:pixels * 0.96 weight:NSFontWeightSemibold];
        NSAttributedString *text = [[NSAttributedString alloc] initWithString:glyph attributes:
            @{NSFontAttributeName:font, NSForegroundColorAttributeName:NSColor.blackColor}];
        const NSSize size = text.size;
        [text drawAtPoint:NSMakePoint((pixels - size.width) / 2.0, (pixels - size.height) / 2.0)];
        [NSGraphicsContext restoreGraphicsState];
        [reps addObject:rep];
    }
    return WriteMultiRepTIFF(reps, path);
}

static bool RenderLogo(NSString *pngPath, NSString *path)
{
    NSImage *logo = [[NSImage alloc] initWithContentsOfFile:pngPath];
    if (!logo)
        return false;
    NSMutableArray<NSBitmapImageRep *> *reps = [NSMutableArray array];
    for (NSInteger pixels : {16, 32})
    {
        NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:pixels
            pixelsHigh:pixels bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO
            colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
        [logo drawInRect:NSMakeRect(0, 0, pixels, pixels) fromRect:NSZeroRect
                  operation:NSCompositingOperationSourceOver fraction:1.0 respectFlipped:YES hints:nil];
        [NSGraphicsContext restoreGraphicsState];
        [reps addObject:rep];
    }
    return WriteMultiRepTIFF(reps, path);
}

int main(int argc, char **argv)
{
    @autoreleasepool
    {
        if (argc != 3) return 2;
        NSString *root = @(argv[1]);
        return Render(@"中", [root stringByAppendingPathComponent:@"Chinese.tiff"]) &&
               Render(@"英", [root stringByAppendingPathComponent:@"English.tiff"]) &&
               RenderLogo(@(argv[2]), [root stringByAppendingPathComponent:@"Logo.tiff"]) ? 0 : 1;
    }
}
