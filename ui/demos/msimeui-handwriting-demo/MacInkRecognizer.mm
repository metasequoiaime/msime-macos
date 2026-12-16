#include "../../src/mac/WinPrelude.h"

#define BOOL MSIME_WIN_BOOL
#include "MacInkRecognizer.h"
#include "string_convert.h"
#undef BOOL

#import <Vision/Vision.h>

#include <algorithm>

namespace msimeui
{
std::vector<std::wstring> RecognizeInkStrokes(const std::vector<std::vector<PointF>> &strokes, const RectF &canvas,
                                              std::wstring *error)
{
    std::vector<std::wstring> results;
    if (strokes.empty() || canvas.width <= 0.0f || canvas.height <= 0.0f)
        return results;
    // 2 倍分辨率、白底黑字，笔画宽度与面板上显示的一致（4 DIP）。
    const CGFloat scale = 2.0;
    const size_t width = static_cast<size_t>(canvas.width * scale);
    const size_t height = static_cast<size_t>(canvas.height * scale);
    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    CGContextRef context = CGBitmapContextCreate(nullptr, width, height, 8, 0, gray, kCGImageAlphaNone);
    CGColorSpaceRelease(gray);
    if (!context)
        return results;
    CGContextSetGrayFillColor(context, 1.0, 1.0);
    CGContextFillRect(context, CGRectMake(0, 0, width, height));
    CGContextTranslateCTM(context, 0, height);
    CGContextScaleCTM(context, scale, -scale);
    CGContextSetGrayStrokeColor(context, 0.0, 1.0);
    CGContextSetLineWidth(context, 4.0);
    CGContextSetLineCap(context, kCGLineCapRound);
    CGContextSetLineJoin(context, kCGLineJoinRound);
    for (const auto &stroke : strokes)
    {
        if (stroke.empty())
            continue;
        CGContextBeginPath(context);
        CGContextMoveToPoint(context, stroke.front().x - canvas.x, stroke.front().y - canvas.y);
        for (const PointF &point : stroke)
            CGContextAddLineToPoint(context, point.x - canvas.x, point.y - canvas.y);
        CGContextStrokePath(context);
    }
    CGImageRef image = CGBitmapContextCreateImage(context);
    CGContextRelease(context);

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
            *error = msime::text::Utf8ToWide(failure.localizedDescription.UTF8String);
        return results;
    }
    for (VNRecognizedTextObservation *observation in request.results)
    {
        for (VNRecognizedText *candidate in [observation topCandidates:10])
        {
            std::wstring text = msime::text::Utf8ToWide(candidate.string.UTF8String);
            if (!text.empty() && std::find(results.begin(), results.end(), text) == results.end())
                results.push_back(std::move(text));
        }
    }
    return results;
}
} // namespace msimeui
