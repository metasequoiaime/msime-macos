// Helpers shared by the control implementations: the shared CoreText factory, hit testing, text
// measurement, the cached text-format layout factory and rounded-rect/label drawing.
#include "msimeui/Controls.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Theme.h"

#include "ControlsInternal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace msimeui
{
namespace controls_detail
{
namespace
{
RectF MakeInsetRect(const RectF &rect, float insetX, float insetY)
{
    return {rect.x + insetX, rect.y + insetY, std::max(rect.width - insetX * 2.0f, 0.0f),
            std::max(rect.height - insetY * 2.0f, 0.0f)};
}
} // namespace

CoreTextFactory *GetSharedCoreTextFactory()
{
    static AppleRef<CoreTextFactory> factory;
    if (!factory)
    {
        CoreTextCreateFactory(CORETEXT_FACTORY_TYPE_SHARED, __uuidof(CoreTextFactory),
                            reinterpret_cast<IUnknown **>(factory.GetAddressOf()));
    }

    return factory.Get();
}

bool PointInRect(const RectF &rect, const PointF &point)
{
    return point.x >= rect.x && point.x <= (rect.x + rect.width) && point.y >= rect.y &&
           point.y <= (rect.y + rect.height);
}

bool PointInRoundedRect(const RectF &rect, float radius, const PointF &point)
{
    if (!PointInRect(rect, point))
    {
        return false;
    }

    const float clampedRadius = std::min(radius, std::min(rect.width, rect.height) * 0.5f);
    if (clampedRadius <= 0.0f)
    {
        return true;
    }

    const float left = rect.x;
    const float top = rect.y;
    const float right = rect.x + rect.width;
    const float bottom = rect.y + rect.height;

    if ((point.x >= left + clampedRadius && point.x <= right - clampedRadius) ||
        (point.y >= top + clampedRadius && point.y <= bottom - clampedRadius))
    {
        return true;
    }

    const float centerX = point.x < left + clampedRadius ? left + clampedRadius : right - clampedRadius;
    const float centerY = point.y < top + clampedRadius ? top + clampedRadius : bottom - clampedRadius;
    const float dx = point.x - centerX;
    const float dy = point.y - centerY;
    return (dx * dx + dy * dy) <= (clampedRadius * clampedRadius);
}

SizeF MeasureText(CoreTextFactory *factory, const std::wstring &rawText, float fontSize, bool bold, float maxWidth)
{
    const std::wstring text = DisplayText(rawText);
    if (!factory)
    {
        return {maxWidth, std::ceil(fontSize * 1.5f)};
    }

    AppleRef<CoreTextFormat> format;
    if (FAILED(factory->CreateTextFormat(
            L"Segoe UI", nullptr, bold ? CORETEXT_FONT_WEIGHT_SEMI_BOLD : CORETEXT_FONT_WEIGHT_NORMAL,
            CORETEXT_FONT_STYLE_NORMAL, CORETEXT_FONT_STRETCH_NORMAL, fontSize, L"", format.GetAddressOf())))
    {
        return {maxWidth, std::ceil(fontSize * 1.5f)};
    }

    format->SetWordWrapping(CORETEXT_WORD_WRAPPING_WRAP);

    AppleRef<CoreTextLayout> layout;
    if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format.Get(), maxWidth,
                                         std::numeric_limits<float>::max(), layout.GetAddressOf())))
    {
        return {maxWidth, std::ceil(fontSize * 1.5f)};
    }

    CORETEXT_TEXT_METRICS metrics = {};
    if (FAILED(layout->GetMetrics(&metrics)))
    {
        return {maxWidth, std::ceil(fontSize * 1.5f)};
    }

    return {std::ceil(metrics.widthIncludingTrailingWhitespace), std::ceil(metrics.height)};
}

AppleRef<CoreTextLayout> CreateCachedTextLayout(CoreTextFactory *factory, const std::wstring &fontFamily,
                                                 const std::wstring &text, float fontSize,
                                                 CORETEXT_FONT_WEIGHT fontWeight, float width, float height,
                                                 CORETEXT_TEXT_ALIGNMENT textAlignment,
                                                 CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment,
                                                 CORETEXT_WORD_WRAPPING wordWrapping,
                                                 const std::vector<std::wstring> &fallbackFamilies)
{
    AppleRef<CoreTextLayout> layout;
    if (!factory)
    {
        return layout;
    }

    AppleRef<CoreTextFormat> format;
    struct TextFormatKey
    {
        std::wstring family;
        std::vector<std::wstring> fallbackFamilies;
        float size = 0.0f;
        CORETEXT_FONT_WEIGHT weight = CORETEXT_FONT_WEIGHT_NORMAL;
        CORETEXT_TEXT_ALIGNMENT textAlignment = CORETEXT_TEXT_ALIGNMENT_LEADING;
        CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment = CORETEXT_PARAGRAPH_ALIGNMENT_NEAR;
        CORETEXT_WORD_WRAPPING wordWrapping = CORETEXT_WORD_WRAPPING_NO_WRAP;
        AppleRef<CoreTextFormat> format;
    };
    static std::vector<TextFormatKey> formatCache;
    for (auto &entry : formatCache)
    {
        if (entry.family == fontFamily && entry.fallbackFamilies == fallbackFamilies && entry.size == fontSize &&
            entry.weight == fontWeight && entry.textAlignment == textAlignment &&
            entry.paragraphAlignment == paragraphAlignment && entry.wordWrapping == wordWrapping && entry.format)
        {
            format = entry.format;
            break;
        }
    }
    if (!format)
    {
        if (FAILED(factory->CreateTextFormat(fontFamily.c_str(), nullptr, fontWeight, CORETEXT_FONT_STYLE_NORMAL,
                                             CORETEXT_FONT_STRETCH_NORMAL, fontSize, L"", format.GetAddressOf())))
        {
            if (FAILED(factory->CreateTextFormat(UiFontFallbackFamily(), nullptr, fontWeight, CORETEXT_FONT_STYLE_NORMAL,
                                                 CORETEXT_FONT_STRETCH_NORMAL, fontSize, L"", format.GetAddressOf())))
            {
                return layout;
            }
        }
        format->SetTextAlignment(textAlignment);
        format->SetParagraphAlignment(paragraphAlignment);
        format->SetWordWrapping(wordWrapping);
        ApplyFontFallback(factory, format.Get(), fallbackFamilies);
        TextFormatKey entry;
        entry.fallbackFamilies = fallbackFamilies;
        entry.family = fontFamily;
        entry.size = fontSize;
        entry.weight = fontWeight;
        entry.textAlignment = textAlignment;
        entry.paragraphAlignment = paragraphAlignment;
        entry.wordWrapping = wordWrapping;
        entry.format = format;
        formatCache.push_back(std::move(entry));
    }

    const std::wstring displayText = DisplayText(text);
    if (FAILED(factory->CreateTextLayout(displayText.c_str(), static_cast<UINT32>(displayText.size()), format.Get(),
                                         width, height, layout.GetAddressOf())))
    {
        layout.Reset();
    }

    return layout;
}

void FillRoundedRect(DeviceResources &deviceResources, const RectF &bounds, float radius, QUARTZ_COLOR_F fill,
                     QUARTZ_COLOR_F stroke, float strokeWidth)
{
    QuartzRenderTarget *target = deviceResources.GetRenderTarget();
    if (!target)
    {
        return;
    }

    QuartzSolidColorBrush *fillBrush = deviceResources.GetSolidColorBrush(fill);
    QuartzSolidColorBrush *strokeBrush = deviceResources.GetSolidColorBrush(stroke);
    if (!fillBrush || !strokeBrush)
    {
        return;
    }

    const auto rounded = Quartz::RoundedRect(
        Quartz::RectF(bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + bounds.height), radius, radius);
    target->FillRoundedRectangle(rounded, fillBrush);
    if (strokeWidth > 0.0f)
    {
        target->DrawRoundedRectangle(rounded, strokeBrush, strokeWidth);
    }
}

void DrawLabel(DeviceResources &deviceResources, const std::wstring &text, float fontSize, bool bold,
               QUARTZ_COLOR_F color, const RectF &rect, CORETEXT_TEXT_ALIGNMENT alignment,
               CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment, CORETEXT_WORD_WRAPPING wrapping)
{
    QuartzRenderTarget *target = deviceResources.GetRenderTarget();
    if (!target)
    {
        return;
    }

    const Theme &theme = ThemeManager::GetCurrent();
    CoreTextFormat *format = deviceResources.GetTextFormat(
        theme.uiFontFamily, fontSize, bold ? CORETEXT_FONT_WEIGHT_SEMI_BOLD : CORETEXT_FONT_WEIGHT_NORMAL, alignment,
        paragraphAlignment, wrapping);
    QuartzSolidColorBrush *brush = deviceResources.GetSolidColorBrush(color);
    if (!format || !brush)
    {
        return;
    }

    const std::wstring displayText = DisplayText(text);
    target->DrawTextW(displayText.c_str(), static_cast<UINT32>(displayText.size()), format,
                      Quartz::RectF(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height), brush);
}
} // namespace controls_detail
} // namespace msimeui
