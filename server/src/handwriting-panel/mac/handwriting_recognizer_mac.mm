// 手写识别：笔画 → 位图 → Vision 文字识别（见 handwriting_recognizer_mac.h）。
// 绘制部分与 ui/demos/msimeui-handwriting-demo/MacInkRecognizer.mm 相同。
#define BOOL MSIME_WIN_BOOL
#include <windows.h>
#undef BOOL

#import <Foundation/Foundation.h>
#import <Vision/Vision.h>
#include <CoreGraphics/CoreGraphics.h>

#define BOOL MSIME_WIN_BOOL
#include "handwriting-panel/mac/handwriting_recognizer_mac.h"
#include "platform/mac/string_convert.h"
#undef BOOL

#include <algorithm>
#include <cwctype>

namespace msimeui
{
namespace
{
void AddUnique(std::vector<std::wstring> &values, std::wstring value)
{
    if (!value.empty() && std::find(values.begin(), values.end(), value) == values.end())
        values.push_back(std::move(value));
}

bool IsCandidateCharacter(wchar_t ch)
{
    return !std::iswspace(static_cast<wint_t>(ch)) && !std::iswpunct(static_cast<wint_t>(ch));
}
} // namespace

std::vector<std::wstring> RecognizeHandwriting(const std::vector<std::vector<PointF>> &strokes, const RectF &canvas,
                                               std::wstring *error)
{
    std::vector<std::wstring> results;
    if (strokes.empty() || canvas.width <= 0.0f || canvas.height <= 0.0f)
        return results;

    @autoreleasepool
    {
        // 白底黑字。Vision 的文字检测找的是「一行字」，一个字铺满整张图时常常检测不到：按笔画的外接框
        // 把字缩放到约 100 像素高、四周留出半个字高的空白，笔画宽度随字高缩放。
        float minX = canvas.x + canvas.width, minY = canvas.y + canvas.height, maxX = canvas.x, maxY = canvas.y;
        for (const auto &stroke : strokes)
        {
            for (const PointF &point : stroke)
            {
                minX = std::min(minX, point.x);
                minY = std::min(minY, point.y);
                maxX = std::max(maxX, point.x);
                maxY = std::max(maxY, point.y);
            }
        }
        if (maxX < minX || maxY < minY)
            return results;
        constexpr CGFloat kGlyphPixels = 100.0;
        const CGFloat extent = std::max<CGFloat>(std::max(maxX - minX, maxY - minY), 1.0);
        const CGFloat scale = kGlyphPixels / extent;
        const CGFloat padding = kGlyphPixels * 0.5;
        const size_t width = static_cast<size_t>((maxX - minX) * scale + padding * 2);
        const size_t height = static_cast<size_t>((maxY - minY) * scale + padding * 2);
        CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
        CGContextRef context = gray ? CGBitmapContextCreate(nullptr, width, height, 8, 0, gray, kCGImageAlphaNone)
                                   : nullptr;
        if (gray)
            CGColorSpaceRelease(gray);
        if (!context)
        {
            if (error)
                *error = L"无法创建识别用的位图";
            return results;
        }
        CGContextSetGrayFillColor(context, 1.0, 1.0);
        CGContextFillRect(context, CGRectMake(0, 0, width, height));
        // 左上原点：翻转 Y 轴，再把外接框左上角移到留白处。
        CGContextTranslateCTM(context, 0, height);
        CGContextScaleCTM(context, 1.0, -1.0);
        CGContextSetGrayStrokeColor(context, 0.0, 1.0);
        CGContextSetLineWidth(context, kGlyphPixels * 0.07);
        CGContextSetLineCap(context, kCGLineCapRound);
        CGContextSetLineJoin(context, kCGLineJoinRound);
        const auto map = [&](const PointF &point) {
            return CGPointMake(padding + (point.x - minX) * scale, padding + (point.y - minY) * scale);
        };
        for (const auto &stroke : strokes)
        {
            if (stroke.empty())
                continue;
            CGContextBeginPath(context);
            const CGPoint first = map(stroke.front());
            CGContextMoveToPoint(context, first.x, first.y);
            for (const PointF &point : stroke)
            {
                const CGPoint mapped = map(point);
                CGContextAddLineToPoint(context, mapped.x, mapped.y);
            }
            CGContextStrokePath(context);
        }
        CGImageRef image = CGBitmapContextCreateImage(context);
        CGContextRelease(context);
        if (!image)
            return results;

        VNRecognizeTextRequest *request = [[VNRecognizeTextRequest alloc] init];
        request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
        request.usesLanguageCorrection = NO;
        request.recognitionLanguages = @[ @"zh-Hans", @"zh-Hant", @"en-US" ];
        VNImageRequestHandler *handler = [[VNImageRequestHandler alloc] initWithCGImage:image options:@{}];
        NSError *failure = nil;
        [handler performRequests:@[ request ] error:&failure];
        CGImageRelease(image);
        if (failure)
        {
            if (error)
                *error = msime::text::Utf8ToWide(failure.localizedDescription.UTF8String ?: "");
            return results;
        }

        std::vector<std::wstring> characters;
        for (VNRecognizedTextObservation *observation in request.results)
        {
            for (VNRecognizedText *candidate in [observation topCandidates:10])
            {
                std::wstring text = msime::text::Utf8ToWide(candidate.string.UTF8String ?: "");
                for (const wchar_t ch : text)
                {
                    if (IsCandidateCharacter(ch))
                        AddUnique(characters, std::wstring(1, ch));
                }
                AddUnique(results, std::move(text));
            }
        }
        for (auto &character : characters)
            AddUnique(results, std::move(character));
    }
    return results;
}
} // namespace msimeui
