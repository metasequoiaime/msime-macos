// Menu flyout rows: MenuFlyoutItem (text, submenu chevron, leading SVG icon, trailing toggle) and
// MenuSeparator.
#include "msimeui/Controls.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Window.h"

#include "ControlsInternal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include "msimeui/apple/QuartzGraphics.h"
#include <utility>
#include "msimeui/apple/AppleRef.h"

namespace msimeui
{
using namespace controls_detail;

namespace
{
constexpr float kTrayMenuFontSize = 14.0f;
constexpr float kTrayMenuItemPad = 8.0f;

float EstimateTrayLabelWidth(const std::wstring &text)
{
    AppleRef<CoreTextLayout> layout = CreateCachedTextLayout(
        GetSharedCoreTextFactory(), UiFontFamily(), text, kTrayMenuFontSize, CORETEXT_FONT_WEIGHT_NORMAL, 4096.0f, 30.0f,
        CORETEXT_TEXT_ALIGNMENT_LEADING, CORETEXT_PARAGRAPH_ALIGNMENT_CENTER, CORETEXT_WORD_WRAPPING_NO_WRAP);
    if (!layout)
    {
        return kTrayMenuFontSize * static_cast<float>(text.size());
    }
    CORETEXT_TEXT_METRICS metrics = {};
    if (FAILED(layout->GetMetrics(&metrics)))
    {
        return kTrayMenuFontSize * static_cast<float>(text.size());
    }
    return std::ceil(metrics.widthIncludingTrailingWhitespace);
}
} // namespace

MenuFlyoutItem::MenuFlyoutItem(std::wstring text, bool hasSubmenu) : text_(std::move(text)), hasSubmenu_(hasSubmenu)
{
    SetHeight(24.0f);
}

void MenuFlyoutItem::SetOnClick(ClickHandler handler)
{
    onClick_ = std::move(handler);
}

void MenuFlyoutItem::SetOnHover(HoverHandler handler)
{
    onHover_ = std::move(handler);
}

void MenuFlyoutItem::SetColors(const QUARTZ_COLOR_F &text, const QUARTZ_COLOR_F &hoverFill)
{
    textColor_ = text;
    hoverFill_ = hoverFill;
    InvalidateVisual();
}

void MenuFlyoutItem::SetHasSubmenu(bool hasSubmenu)
{
    hasSubmenu_ = hasSubmenu;
    InvalidateVisual();
}

void MenuFlyoutItem::SetLeadingSvg(std::string svgUtf8)
{
    leadingSvg_ = std::move(svgUtf8);
    svgDocument_.Reset();
    InvalidateMeasure();
    InvalidateVisual();
}

void MenuFlyoutItem::SetTrailingToggle(bool show)
{
    if (showToggle_ == show)
    {
        return;
    }
    showToggle_ = show;
    InvalidateMeasure();
    InvalidateVisual();
}

void MenuFlyoutItem::SetToggleOn(bool on)
{
    if (toggleOn_ == on)
    {
        return;
    }
    toggleOn_ = on;
    InvalidateVisual();
}

bool MenuFlyoutItem::IsToggleOn() const
{
    return toggleOn_;
}

bool MenuFlyoutItem::UsesTrayLayout() const
{
    return !leadingSvg_.empty() || showToggle_;
}

RectF MenuFlyoutItem::ToggleHitRect() const
{
    constexpr float kToggleWidth = 32.0f;
    constexpr float kToggleHeight = 16.0f;
    return {bounds_.x + bounds_.width - kTrayMenuItemPad - kToggleWidth,
            bounds_.y + (bounds_.height - kToggleHeight) * 0.5f, kToggleWidth, kToggleHeight};
}

SizeF MenuFlyoutItem::Measure(const SizeF &availableSize)
{
    if (UsesTrayLayout())
    {
        constexpr float kIcon = 18.0f;
        constexpr float kIconGap = 8.0f;
        constexpr float kToggleWidth = 32.0f;
        constexpr float kToggleGap = 8.0f;
        // HTML .menu { min-width: 12em } inherits body 16px, minus 4px item margins.
        constexpr float kMinItemWidth = 12.0f * 16.0f - 8.0f;
        float width = kTrayMenuItemPad + kIcon + kIconGap + EstimateTrayLabelWidth(text_);
        width += (showToggle_ ? (kToggleGap + kToggleWidth) : 0.0f) + kTrayMenuItemPad;
        width = (std::max)(width, kMinItemWidth);
        if (availableSize.width > 1.0f)
        {
            width = (std::min)(width, availableSize.width);
        }
        return {width, 36.0f};
    }
    const float chevron = hasSubmenu_ ? 16.0f : 0.0f;
    const float width = (std::min)((std::max)(availableSize.width, 88.0f + chevron), 220.0f);
    return {width, 24.0f};
}

void MenuFlyoutItem::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void MenuFlyoutItem::Render(DeviceResources &deviceResources)
{
    QuartzRenderTarget *target = deviceResources.GetRenderTarget();
    if (!target)
    {
        return;
    }

    const bool tray = UsesTrayLayout();
    // Tray rows are inset 4 DIP inside a 10 DIP card, so 6 keeps the corners concentric.
    const float hoverRadius = tray ? 6.0f : 4.0f;
    if (hovered_ || pressed_)
    {
        FillRoundedRect(deviceResources, bounds_, hoverRadius, hoverFill_, hoverFill_, 0.0f);
    }

    const wchar_t *fontFamily = UiFontFamily();
    const float pad = tray ? kTrayMenuItemPad : 4.0f;
    const float iconSize = leadingSvg_.empty() ? 0.0f : 18.0f;
    const float iconGap = leadingSvg_.empty() ? 0.0f : 8.0f;
    const float chevronReserve =
        hasSubmenu_ ? 16.0f : (showToggle_ ? kTrayMenuItemPad + 32.0f + 4.0f : (tray ? 4.0f : 4.0f));
    const float textX = bounds_.x + pad + iconSize + iconGap;
    const float textWidth = (std::max)(bounds_.width - (textX - bounds_.x) - chevronReserve, 1.0f);
    if (!textLayout_ || cachedLayoutWidth_ != textWidth || cachedFontFamily_ != fontFamily)
    {
        textLayout_ = CreateCachedTextLayout(deviceResources.GetCoreTextFactory(), fontFamily, text_,
                                             tray ? kTrayMenuFontSize : 14.0f, CORETEXT_FONT_WEIGHT_NORMAL, textWidth,
                                             bounds_.height, CORETEXT_TEXT_ALIGNMENT_LEADING,
                                             CORETEXT_PARAGRAPH_ALIGNMENT_CENTER, CORETEXT_WORD_WRAPPING_NO_WRAP);
        cachedLayoutWidth_ = textWidth;
        cachedFontFamily_ = fontFamily;
    }

    if (QuartzSolidColorBrush *brush = deviceResources.GetSolidColorBrush(textColor_))
    {
        if (!leadingSvg_.empty())
        {
            const float iconY = bounds_.y + (bounds_.height - iconSize) * 0.5f;
            const RectF iconRect = {bounds_.x + pad, iconY, iconSize, iconSize};
            char hex[8];
            std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", static_cast<int>(textColor_.r * 255.0f + 0.5f),
                          static_cast<int>(textColor_.g * 255.0f + 0.5f),
                          static_cast<int>(textColor_.b * 255.0f + 0.5f));
            std::string tinted = leadingSvg_;
            for (size_t pos = 0; (pos = tinted.find("currentColor", pos)) != std::string::npos;)
            {
                tinted.replace(pos, 12, hex);
                pos += 7;
            }
            AppleRef<QuartzDeviceContext5> dc5;
            if (SUCCEEDED(target->QueryInterface(IID_PPV_ARGS(&dc5))))
            {
                if (!svgDocument_ || svgContext_ != dc5.Get() || svgTintCache_ != tinted)
                {
                    svgDocument_.Reset();
                    AppleRef<IStream> stream;
                    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE *>(tinted.data()),
                                                    static_cast<UINT>(tinted.size())));
                    AppleRef<QuartzSvgDocument> document;
                    if (stream && SUCCEEDED(dc5->CreateSvgDocument(stream.Get(), Quartz::SizeF(iconSize, iconSize),
                                                                   document.GetAddressOf())))
                    {
                        svgDocument_ = document;
                        svgContext_ = dc5.Get();
                        svgTintCache_ = tinted;
                    }
                }
                if (svgDocument_)
                {
                    AppleRef<QuartzSvgDocument> document;
                    svgDocument_.As(&document);
                    if (document)
                    {
                        document->SetViewportSize(Quartz::SizeF(iconSize, iconSize));
                        QUARTZ_MATRIX_3X2_F previous = Quartz::Matrix3x2F::Identity();
                        dc5->GetTransform(&previous);
                        dc5->SetTransform(previous * Quartz::Matrix3x2F::Translation(iconRect.x, iconRect.y));
                        dc5->DrawSvgDocument(document.Get());
                        dc5->SetTransform(previous);
                    }
                }
            }
        }
        if (textLayout_)
        {
            target->DrawTextLayout(Quartz::Point2F(textX, bounds_.y), textLayout_.Get(), brush,
                                   QUARTZ_DRAW_TEXT_OPTIONS_CLIP);
        }
        if (hasSubmenu_)
        {
            const float cx = bounds_.x + bounds_.width - 8.0f;
            const float cy = bounds_.y + bounds_.height * 0.5f;
            const float dx = 3.25f;
            const float dy = 4.0f;
            target->DrawLine(Quartz::Point2F(cx - dx, cy - dy), Quartz::Point2F(cx + 1.0f, cy), brush, 1.25f);
            target->DrawLine(Quartz::Point2F(cx + 1.0f, cy), Quartz::Point2F(cx - dx, cy + dy), brush, 1.25f);
        }
    }

    if (showToggle_)
    {
        const RectF track = ToggleHitRect();
        const QUARTZ_COLOR_F off = Quartz::ColorF(textColor_.r > 0.5f ? 0x555555 : 0xC8C8C8);
        const QUARTZ_COLOR_F on = Quartz::ColorF(0x8E8CD8);
        FillRoundedRect(deviceResources, track, 8.0f, toggleOn_ ? on : off, toggleOn_ ? on : off, 0.0f);
        const float thumb = 14.0f;
        const float thumbX = track.x + 1.0f + (toggleOn_ ? 16.0f : 0.0f);
        const float thumbY = track.y + 1.0f;
        if (QuartzSolidColorBrush *thumbBrush = deviceResources.GetSolidColorBrush(Quartz::ColorF(0xFFFFFF)))
        {
            target->FillEllipse(
                Quartz::Ellipse(Quartz::Point2F(thumbX + thumb * 0.5f, thumbY + thumb * 0.5f), thumb * 0.5f, thumb * 0.5f),
                thumbBrush);
        }
    }
}

bool MenuFlyoutItem::HitTest(const PointF &point) const
{
    return PointInRect(bounds_, point);
}

bool MenuFlyoutItem::IsFocusable() const
{
    return true;
}

void MenuFlyoutItem::SetHovered(bool hovered)
{
    if (hovered_ == hovered)
    {
        return;
    }
    hovered_ = hovered;
    InvalidateVisual();
    if (onHover_)
    {
        const auto handler = onHover_;
        handler(hovered_);
    }
}

bool MenuFlyoutItem::OnMouseDown(const POINT &point, WPARAM keyState)
{
    (void)keyState;
    if (!window_)
    {
        return false;
    }
    pressed_ = HitTest(window_->ClientPixelsToDips(point));
    InvalidateVisual();
    return pressed_;
}

bool MenuFlyoutItem::OnMouseUp(const POINT &point, WPARAM keyState)
{
    (void)keyState;
    if (!window_ || !pressed_)
    {
        return false;
    }
    const bool shouldClick = HitTest(window_->ClientPixelsToDips(point));
    pressed_ = false;
    InvalidateVisual();
    if (shouldClick && onClick_ && !hasSubmenu_)
    {
        // A menu item's handler almost always closes the menu it lives in, which
        // drops the last reference to this item and destroys onClick_ while its
        // operator() is still on the stack. The handler body then reloads its
        // captures from freed storage the teardown has already recycled. Copy the
        // handler so the closure outlives the call; nothing below touches *this*.
        ClickHandler handler = onClick_;
        if (showToggle_)
        {
            if (PointInRect(ToggleHitRect(), window_->ClientPixelsToDips(point)))
            {
                toggleOn_ = !toggleOn_;
                InvalidateVisual();
                handler();
            }
        }
        else
        {
            handler();
        }
    }
    return true;
}

bool MenuFlyoutItem::OnMouseMove(const POINT &point, WPARAM keyState)
{
    (void)keyState;
    if (!window_)
    {
        return false;
    }
    SetHovered(HitTest(window_->ClientPixelsToDips(point)));
    return hovered_;
}

void MenuFlyoutItem::OnMouseLeave()
{
    pressed_ = false;
    SetHovered(false);
}

bool MenuFlyoutItem::KeepsPopupsOpenOnClick() const
{
    return true;
}

HCURSOR MenuFlyoutItem::GetCursor() const
{
    return LoadCursor(nullptr, IDC_ARROW);
}

void MenuSeparator::SetColor(const QUARTZ_COLOR_F &color)
{
    color_ = color;
    InvalidateVisual();
}

SizeF MenuSeparator::Measure(const SizeF &availableSize)
{
    return {(std::min)((std::max)(availableSize.width, 72.0f), 220.0f), 7.0f};
}

void MenuSeparator::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void MenuSeparator::Render(DeviceResources &deviceResources)
{
    QuartzRenderTarget *target = deviceResources.GetRenderTarget();
    if (!target)
    {
        return;
    }
    if (QuartzSolidColorBrush *brush = deviceResources.GetSolidColorBrush(color_))
    {
        const float y = bounds_.y + bounds_.height * 0.5f;
        target->DrawLine(Quartz::Point2F(bounds_.x + 5.0f, y), Quartz::Point2F(bounds_.x + bounds_.width - 5.0f, y), brush,
                         1.0f);
    }
}

bool MenuSeparator::HitTest(const PointF &point) const
{
    return PointInRect(bounds_, point);
}
} // namespace msimeui
