// HIToolbox uses the alpha mask of each 16-point TIFF representation.
#import <AppKit/AppKit.h>
#include <initializer_list>

static bool Render(NSString *glyph, NSString *path)
{
    NSMutableArray *pages = [NSMutableArray array];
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
        rep.size = NSMakeSize(16, 16);
        [pages addObject:rep];
    }
    return [[NSBitmapImageRep TIFFRepresentationOfImageRepsInArray:pages] writeToFile:path atomically:YES];
}

int main(int argc, char **argv)
{
    @autoreleasepool
    {
        if (argc != 2) return 2;
        NSString *root = @(argv[1]);
        return Render(@"中", [root stringByAppendingPathComponent:@"Chinese.tiff"]) &&
               Render(@"英", [root stringByAppendingPathComponent:@"English.tiff"]) ? 0 : 1;
    }
}
