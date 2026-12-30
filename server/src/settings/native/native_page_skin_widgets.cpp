#include "settings/native/native_page_skin_common.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Window.h"

#include "window/floating_toolbar_icons.h"
#include "window/floating_toolbar_metrics.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>

using msimeui::apple::AppleRef;

namespace native_settings
{
namespace skinpreview
{
namespace
{
bool HitSelf(msimeui::Window *window, const msimeui::Visual &visual, const POINT &point)
{
    return window && visual.HitTest(window->ClientPixelsToDips(point));
}

void DrawCentered(msimeui::DeviceResources &dr, const std::wstring &text, const TextStyle &style, const RectF &box,
                  const QUARTZ_COLOR_F &color)
{
    TextLayout layout;
    layout.Set(text, style);
    const SizeF size = layout.Measure(100000.0f);
    layout.Draw(dr, {box.x + (box.width - size.width) * 0.5f, box.y + (box.height - size.height) * 0.5f}, color,
                100000.0f);
}

bool PushRoundedClipLayer(msimeui::DeviceResources &dr, const RectF &rect, float radius)
{
    QuartzRenderTarget *target = dr.GetRenderTarget();
    if (!target)
        return false;
    AppleRef<QuartzFactory> factory;
    target->GetFactory(factory.GetAddressOf());
    AppleRef<QuartzRoundedRectangleGeometry> geometry;
    AppleRef<QuartzLayer> layer;
    if (!factory ||
        FAILED(factory->CreateRoundedRectangleGeometry(Quartz::RoundedRect(ToD2D(rect), radius, radius),
                                                       geometry.GetAddressOf())) ||
        FAILED(target->CreateLayer(nullptr, layer.GetAddressOf())))
        return false;
    // A clip-only layer initialized from what is below keeps ClearType text working in it.
    target->PushLayer(Quartz::LayerParameters(Quartz::InfiniteRect(), geometry.Get(), QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE,
                                            Quartz::IdentityMatrix(), 1.0f, nullptr,
                                            QUARTZ_LAYER_OPTIONS_INITIALIZE_FOR_CLEARTYPE),
                      layer.Get());
    return true;
}

struct ToolbarIcon
{
    std::string_view svg;
    int item; // index into Options::items, -1 always shown
};

// The macOS toolbar design's SVG icons (../msime-design/assets/fluent-icons) in the order
// of ftb/default.html after the preview strips #en, #fullwidth and #puncEn.
const ToolbarIcon kToolbarIcons[] = {
    {toolbar_icons::kStatusCn, -1},  {toolbar_icons::kWidthHalf, 0}, {toolbar_icons::kPunctCn, 1},
    {toolbar_icons::kScriptSimp, 2}, {toolbar_icons::kEmoji, 3},     {toolbar_icons::kKeyboard, 4},
    {toolbar_icons::kHandwriting, 5}, {toolbar_icons::kSettings, 6},
};

// The design draws the SVG at 16px in an 18px button slot.
constexpr float kToolbarIconSizeFactor =
    floating_toolbar_metrics::kIconSize / floating_toolbar_metrics::kButtonSize;

// The skin's button keys for kToolbarIcons, in the same order, with the state each icon shows:
// Chinese input, half width, Chinese punctuation, simplified.
const ToolbarImageButtonRequest kToolbarButtons[] = {
    {"status", "cn"}, {"fullwidth", "half"},   {"punctuation", "cn"}, {"character_set", "simplified"},
    {"emoji", ""},    {"screen_keyboard", ""}, {"handwriting", ""},   {"settings", ""},
};
static_assert(std::size(kToolbarButtons) == std::size(kToolbarIcons));

size_t ToolbarIconIndex(const std::string &key)
{
    for (size_t i = 0; i < std::size(kToolbarButtons); ++i)
    {
        if (kToolbarButtons[i].key == key)
            return i;
    }
    return 0;
}
} // namespace

// ---------------------------------------------------------------------------------
// ToolbarPreview
// ---------------------------------------------------------------------------------
void ToolbarPreview::Set(const ToolbarLook &look, const Options &options)
{
    look_ = look;
    options_ = options;
    slots_.clear();
    if (look_.imageMode && look_.package)
    {
        // The buttons the toolbar would show, placed by the same rules as the toolbar itself.
        std::vector<ToolbarImageButtonRequest> shown;
        for (size_t i = 0; i < std::size(kToolbarIcons); ++i)
        {
            if (kToolbarIcons[i].item < 0 || options_.items[kToolbarIcons[i].item])
                shown.push_back(kToolbarButtons[i]);
        }
        slots_ = LayoutToolbarImageButtons(*look_.package, shown);
    }
    InvalidateMeasure();
    InvalidateVisual();
}

SizeF ToolbarPreview::ImageExtent() const
{
    SizeF extent = look_.imageSize;
    for (const auto &slot : slots_)
    {
        extent.width = std::max(extent.width, static_cast<float>(slot.xDip + slot.widthDip));
        extent.height = std::max(extent.height, static_cast<float>(slot.yDip + slot.heightDip));
    }
    return extent;
}

float ToolbarPreview::BarWidth() const
{
    const float s = options_.scale * options_.iconSize / floating_toolbar_metrics::kBaseIconSizeSetting;
    int count = 0;
    for (const auto &entry : kToolbarIcons)
        count += entry.item < 0 || options_.items[entry.item] ? 1 : 0;
    const float width = 2.0f * floating_toolbar_metrics::kBorderWidth + floating_toolbar_metrics::kPaddingLeft +
                        floating_toolbar_metrics::kHandleWidth + floating_toolbar_metrics::kDividerMarginLeft +
                        floating_toolbar_metrics::kDividerWidth + floating_toolbar_metrics::kDividerMarginRight +
                        count * floating_toolbar_metrics::kButtonSize +
                        std::max(count - 1, 0) * floating_toolbar_metrics::kButtonGap +
                        floating_toolbar_metrics::kPaddingRight;
    return width * s;
}

float ToolbarPreview::ImageScale() const
{
    return options_.scale * options_.iconSize / floating_toolbar_metrics::kBaseIconSizeSetting;
}

SizeF ToolbarPreview::Measure(const SizeF &availableSize)
{
    if (look_.imageMode)
    {
        const float s = ImageScale();
        const SizeF extent = ImageExtent();
        return {options_.centered ? availableSize.width : std::min(extent.width * s, availableSize.width),
                extent.height * s};
    }
    const float height = floating_toolbar_metrics::kBarHeight *
                         (options_.scale * options_.iconSize / floating_toolbar_metrics::kBaseIconSizeSetting);
    return {options_.centered ? availableSize.width : std::min(BarWidth(), availableSize.width), height};
}

void ToolbarPreview::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void ToolbarPreview::Render(msimeui::DeviceResources &dr)
{
    QuartzRenderTarget *target = dr.GetRenderTarget();
    if (!target)
        return;
    if (look_.imageMode)
    {
        RenderImage(dr);
        return;
    }
    const float s = options_.scale * options_.iconSize / floating_toolbar_metrics::kBaseIconSizeSetting;
    const float border = floating_toolbar_metrics::kBorderWidth * s;
    const float width = BarWidth();
    const float height = floating_toolbar_metrics::kBarHeight * s;
    const float x = options_.centered ? std::round(bounds_.x + (bounds_.width - width) * 0.5f) : bounds_.x;
    const RectF bar = {x, bounds_.y, width, height};
    const float radius = look_.radius * s;

    if (options_.shadow)
    {
        for (size_t i = 0; i < look_.shadows.size() && i < 2; ++i)
        {
            const auto &shadow = look_.shadows[i];
            const msimeui::ShadowPass pass = {shadow.blur * 0.5f, shadow.alpha, shadow.x, shadow.y};
            shadows_[i].Render(target, bar, radius, &pass, 1);
        }
    }
    FillRounded(dr, bar, radius, look_.bg);
    StrokeRounded(dr, bar, radius, look_.border, border);

    float cx = bar.x + border + floating_toolbar_metrics::kPaddingLeft * s;
    const float cy = bar.y + height * 0.5f;
    const float handleWidth = floating_toolbar_metrics::kHandleWidth * s;
    const float handleHeight = floating_toolbar_metrics::kHandleHeight * s;
    FillRounded(dr, {cx, cy - handleHeight * 0.5f, handleWidth, handleHeight},
                floating_toolbar_metrics::kHandleRadius * s, look_.handle);
    cx += handleWidth + floating_toolbar_metrics::kDividerMarginLeft * s;
    const float dividerWidth = floating_toolbar_metrics::kDividerWidth * s;
    FillRect(dr, {cx, bar.y + border, dividerWidth, height - border * 2.0f}, look_.divider);
    cx += dividerWidth + floating_toolbar_metrics::kDividerMarginRight * s;

    const float button = floating_toolbar_metrics::kButtonSize * s;
    const float gap = floating_toolbar_metrics::kButtonGap * s;
    const float visual = floating_toolbar_metrics::kIconSize * s;
    bool first = true;
    for (const auto &entry : kToolbarIcons)
    {
        if (entry.item >= 0 && !options_.items[entry.item])
            continue;
        if (!first)
            cx += gap;
        first = false;
        DrawIcon(dr, entry.svg, {cx + (button - visual) * 0.5f, cy - visual * 0.5f, visual, visual}, look_.icon);
        cx += button;
    }
}

void ToolbarPreview::RenderImage(msimeui::DeviceResources &dr)
{
    QuartzRenderTarget *target = dr.GetRenderTarget();
    AppleRef<QuartzDeviceContext> context;
    target->QueryInterface(IID_PPV_ARGS(context.GetAddressOf()));
    const auto draw = [&](QuartzBitmap *bitmap, const RectF &box) {
        if (context)
            context->DrawBitmap(bitmap, ToD2D(box), 1.0f, QUARTZ_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        else
            target->DrawBitmap(bitmap, ToD2D(box));
    };

    // The background stretched to its declared size and the buttons LayoutToolbarImageButtons placed
    // for the shown ones, as on the real toolbar; the whole is centered by its full extent.
    const float s = ImageScale();
    const float width = ImageExtent().width * s;
    const float x = options_.centered ? std::round(bounds_.x + (bounds_.width - width) * 0.5f) : bounds_.x;
    const float y = bounds_.y;
    const auto path = [&](const std::string &relative) {
        return (look_.directory / std::filesystem::u8path(relative)).lexically_normal().wstring();
    };
    if (QuartzBitmap *background = PreviewFrame(dr, look_.image, look_.animated))
        draw(background, {x, y, look_.imageSize.width * s, look_.imageSize.height * s});
    for (const auto &slot : slots_)
    {
        const ToolbarIcon &entry = kToolbarIcons[ToolbarIconIndex(slot.key)];
        const RectF box = {x + static_cast<float>(slot.xDip) * s, y + static_cast<float>(slot.yDip) * s,
                           static_cast<float>(slot.widthDip) * s, static_cast<float>(slot.heightDip) * s};
        if (!slot.background.empty())
        {
            if (QuartzBitmap *plate = PreviewFrame(dr, path(slot.background), look_.animated))
                draw(plate, box);
        }
        if (!slot.image.empty())
        {
            // Fitted into the box keeping its aspect, as the toolbar's Uniform stretch does.
            QUARTZ_SIZE_F size{};
            QuartzBitmap *bitmap = PreviewFrame(dr, path(slot.image), look_.animated, &size);
            if (bitmap && size.width > 0.0f && size.height > 0.0f)
            {
                const float fit = std::min(box.width / size.width, box.height / size.height);
                const SizeF fitted = {size.width * fit, size.height * fit};
                draw(bitmap, {box.x + (box.width - fitted.width) * 0.5f, box.y + (box.height - fitted.height) * 0.5f,
                              fitted.width, fitted.height});
            }
            continue;
        }
        const float shorter = std::min(box.width, box.height);
        const float visual =
            slot.iconSizeDip > 0.0 ? static_cast<float>(slot.iconSizeDip) * s : shorter * kToolbarIconSizeFactor;
        DrawIcon(dr, entry.svg,
                 {box.x + (box.width - visual) * 0.5f, box.y + (box.height - visual) * 0.5f, visual, visual},
                 look_.icon);
    }
}
// ---------------------------------------------------------------------------------
// CaretStatePreview
// ---------------------------------------------------------------------------------
void CaretStatePreview::Set(const CandidateLook &look, const std::string &position, QUARTZ_COLOR_F textOverride)
{
    look_ = look;
    position_ = position.empty() ? "top-left" : position;
    textOverride_ = textOverride;
    InvalidateVisual();
}

int CaretStatePreview::Columns(float width) const
{
    // @container (max-width: 569px): two columns.
    return width <= 569.0f ? 2 : 4;
}

SizeF CaretStatePreview::Measure(const SizeF &availableSize)
{
    const int rows = Columns(availableSize.width) == 2 ? 2 : 1;
    return {availableSize.width, rows * 132.0f + (rows - 1) * 14.0f};
}

void CaretStatePreview::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void CaretStatePreview::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    const int columns = Columns(bounds_.width);
    const float total = columns * 132.0f + (columns - 1) * 14.0f;
    const float left = std::round(bounds_.x + (bounds_.width - total) * 0.5f);
    const bool middle = position_ == "top" || position_ == "bottom";
    const bool right = position_ == "top-right" || position_ == "bottom-right";
    const bool bottom = position_.rfind("bottom", 0) == 0;
    const float caretLeft = middle ? 65.0f : right ? 15.0f : 109.0f;
    const QUARTZ_COLOR_F text = textOverride_.a > 0.0f ? textOverride_ : look_.text;
    TextStyle badgeStyle;
    badgeStyle.family = L"Microsoft YaHei UI";
    badgeStyle.size = 20.0f;
    const float border = CssBorder();

    for (int i = 0; i < 4; ++i)
    {
        const int row = i / columns;
        const int column = i % columns;
        const RectF tile = {left + column * (132.0f + 14.0f), bounds_.y + row * (132.0f + 14.0f), 132.0f, 132.0f};
        FillRounded(dr, tile, 6.0f, p.surfaceSubtle);
        StrokeRounded(dr, tile, 6.0f, p.border, 1.0f);
        const float ox = tile.x + border;
        const float oy = tile.y + border;
        FillRect(dr, {ox + caretLeft, oy + 59.0f, 2.0f, 24.0f}, p.text);

        const bool punctuation = i == 1;
        const float width = punctuation ? 94.0f : 30.0f;
        float bx = ox + (130.0f - 29.0f - width);
        if (middle)
            bx = ox + 65.0f - width * 0.5f;
        else if (right)
            bx = ox + 23.0f;
        const RectF badge = {bx, oy + (bottom ? 89.0f : 23.0f), width, 30.0f};
        FillRect(dr, badge, look_.bg);
        StrokeRounded(dr, badge, 0.0f, look_.border, 1.0f);
        if (punctuation)
        {
            DrawCentered(dr, L"，。", badgeStyle, {badge.x - 1.0f + border, badge.y, 64.0f, badge.height}, text);
            DrawCentered(dr, L"中", badgeStyle,
                         {badge.x + badge.width - border + 1.0f - 30.0f, badge.y, 30.0f, badge.height}, text);
        }
        else
        {
            const wchar_t *labels[] = {L"中", L"", L"全", L"简"};
            DrawCentered(dr, labels[i], badgeStyle, badge, text);
        }
    }
}

// ---------------------------------------------------------------------------------
// FlushCard
// ---------------------------------------------------------------------------------
FlushCard &FlushCard::Add(VisualPtr child)
{
    AddChild(std::move(child));
    return *this;
}

void FlushCard::SetOpacity(float opacity)
{
    opacity_ = opacity;
    InvalidateVisual();
}

void FlushCard::SetClip(bool clip)
{
    clip_ = clip;
    InvalidateVisual();
}

SizeF FlushCard::Measure(const SizeF &availableSize)
{
    const float border = CssBorder();
    const float inner = std::max(availableSize.width - border * 2.0f, 0.0f);
    sizes_.clear();
    float height = border * 2.0f;
    for (const auto &child : children_)
    {
        const SizeF size = child->MeasureInLayout({inner, availableSize.height});
        sizes_.push_back(size);
        height += size.height;
    }
    return {availableSize.width, height};
}

void FlushCard::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    const float border = CssBorder();
    float y = finalRect.y + border;
    for (size_t i = 0; i < children_.size(); ++i)
    {
        children_[i]->ArrangeInLayout(
            {finalRect.x + border, y, std::max(finalRect.width - border * 2.0f, 0.0f), sizes_[i].height});
        y += sizes_[i].height;
    }
}

void FlushCard::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    constexpr float kRadius = 8.0f;
    const bool faded = opacity_ < 1.0f;
    if (faded)
        PushOpacity(dr, opacity_);
    msimeui::ShadowPass passes[2] = {};
    for (int i = 0; i < p.cardShadowCount; ++i)
        passes[i] = {p.cardShadow[i].sigma, p.cardShadow[i].alpha, 0.0f, p.cardShadow[i].offsetY};
    shadow_.Render(dr.GetRenderTarget(), bounds_, kRadius, passes, static_cast<size_t>(p.cardShadowCount));
    FillRounded(dr, bounds_, kRadius, Over(p.cardBg, p.chromeBg));
    const float border = CssBorder();
    const bool clipped = clip_ && PushRoundedClipLayer(dr, Inflate(bounds_, -border), kRadius - border);
    for (const auto &child : children_)
    {
        if (dr.IsVisible(Inflate(child->GetBounds(), 64.0f)))
            child->Render(dr);
    }
    if (clipped)
        dr.GetRenderTarget()->PopLayer();
    StrokeRounded(dr, bounds_, kRadius, p.border, 1.0f);
    if (faded)
        PopOpacity(dr);
}

// ---------------------------------------------------------------------------------
// Band
// ---------------------------------------------------------------------------------
Band::Band(VisualPtr child, Thickness padding) : msimeui::Container(std::move(child)), bandPadding_(padding)
{
}

void Band::SetBandPadding(Thickness padding)
{
    bandPadding_ = padding;
    InvalidateMeasure();
}

void Band::SetBackground(std::function<QUARTZ_COLOR_F()> background)
{
    background_ = std::move(background);
}

void Band::SetTopRule(std::function<QUARTZ_COLOR_F()> color)
{
    topRule_ = std::move(color);
}

void Band::SetBottomRule(std::function<QUARTZ_COLOR_F()> color)
{
    bottomRule_ = std::move(color);
}

void Band::SetMinHeight(float height)
{
    bandMinHeight_ = height;
}

void Band::SetClip(bool clip)
{
    clip_ = clip;
}

void Band::SetDimmed(bool dimmed, float opacity)
{
    if (dimmed_ == dimmed)
        return;
    dimmed_ = dimmed;
    dimOpacity_ = opacity;
    InvalidateVisual();
}

SizeF Band::Measure(const SizeF &availableSize)
{
    const float top = topRule_ ? CssBorder() : 0.0f;
    const float bottom = bottomRule_ ? CssBorder() : 0.0f;
    padding_ = {bandPadding_.left, bandPadding_.top + top, bandPadding_.right, bandPadding_.bottom + bottom};
    SizeF size = msimeui::Container::Measure(availableSize);
    size.width = availableSize.width;
    size.height = std::max(size.height, bandMinHeight_);
    return size;
}

void Band::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    if (child_)
    {
        const RectF content = GetContentRect();
        const SizeF size = child_->MeasureInLayout({content.width, content.height});
        child_->ArrangeInLayout({content.x, content.y, content.width, std::max(size.height, 0.0f)});
    }
}

void Band::Render(msimeui::DeviceResources &dr)
{
    if (background_)
        FillRect(dr, bounds_, background_());
    if (topRule_)
        FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, topRule_());
    if (bottomRule_)
        FillRect(dr, {bounds_.x, bounds_.y + bounds_.height - CssBorder(), bounds_.width, CssBorder()}, bottomRule_());
    if (clip_)
        dr.PushClip(bounds_);
    if (dimmed_)
        PushOpacity(dr, dimOpacity_);
    msimeui::Container::Render(dr);
    if (dimmed_)
        PopOpacity(dr);
    if (clip_)
        dr.PopClip();
}

msimeui::Visual *Band::FindVisualAt(const PointF &point)
{
    if (dimmed_)
        return HitTest(point) ? this : nullptr;
    return msimeui::Container::FindVisualAt(point);
}

msimeui::Visual *Band::FindFocusableAt(const PointF &point)
{
    return dimmed_ ? nullptr : msimeui::Container::FindFocusableAt(point);
}

// ---------------------------------------------------------------------------------
// PillButton
// ---------------------------------------------------------------------------------
namespace
{
TextStyle PillStyle()
{
    TextStyle style;
    style.size = kFontCaption;
    style.lineHeight = 1.0f;
    return style;
}
} // namespace

PillButton::PillButton(std::wstring text, float height) : text_(std::move(text)), height_(height)
{
}

void PillButton::SetText(std::wstring text)
{
    if (text == text_)
        return;
    text_ = std::move(text);
    InvalidateMeasure();
    InvalidateVisual();
}

void PillButton::SetActive(bool active)
{
    if (active_ == active)
        return;
    active_ = active;
    InvalidateVisual();
}

bool PillButton::IsActive() const
{
    return active_;
}

void PillButton::SetOnClick(std::function<void()> handler)
{
    onClick_ = std::move(handler);
}

SizeF PillButton::Measure(const SizeF &availableSize)
{
    return {std::min(MeasureTextWidth(text_, PillStyle()) + 20.0f + CssBorder() * 2.0f, availableSize.width), height_};
}

void PillButton::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void PillButton::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    if (active_)
    {
        FillRounded(dr, bounds_, 6.0f, p.accentSoft);
        StrokeRounded(dr, bounds_, 6.0f, p.accentSoftBorder, 1.0f);
        DrawCentered(dr, text_, PillStyle(), bounds_, p.accent);
        return;
    }
    if (hovered_)
        FillRounded(dr, bounds_, 6.0f, p.buttonSecondaryBg);
    StrokeRounded(dr, bounds_, 6.0f, p.border, 1.0f);
    DrawCentered(dr, text_, PillStyle(), bounds_, hovered_ ? p.text : p.textMuted);
}

bool PillButton::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = HitSelf(window_, *this, point);
    return pressed_;
}

bool PillButton::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    if (HitSelf(window_, *this, point) && onClick_)
    {
        // A handler may tear down the visual that owns onClick_ while it runs.
        const auto handler = onClick_;
        handler();
    }
    return true;
}

void PillButton::OnMouseEnter()
{
    hovered_ = true;
    InvalidateVisual();
}

void PillButton::OnMouseLeave()
{
    hovered_ = false;
    pressed_ = false;
    InvalidateVisual();
}

HCURSOR PillButton::GetCursor() const
{
    return LoadCursor(nullptr, IDC_HAND);
}

// ---------------------------------------------------------------------------------
// PickCard
// ---------------------------------------------------------------------------------
void PickCard::SetOnActivate(std::function<void()> handler)
{
    onActivate_ = std::move(handler);
}

void PickCard::SetActive(bool active)
{
    if (active_ == active)
        return;
    active_ = active;
    InvalidateVisual();
}

void PickCard::SetSelectable(bool selectable)
{
    if (selectable_ == selectable)
        return;
    selectable_ = selectable;
    pressed_ = false;
    // focused_ mirrors the window's focused visual and is left alone: the window keeps
    // routing keys here, so clearing it would let Enter switch the skin with no focus ring
    // once the card is selectable again. Render and OnKeyDown gate on selectable_ instead.
    if (!selectable_)
        hovered_ = false;
    InvalidateVisual();
}

bool PickCard::IsActive() const
{
    return active_;
}

bool PickCard::IsSelectable() const
{
    return selectable_;
}

bool PickCard::ShowsFocus() const
{
    return focused_ && selectable_;
}

msimeui::Visual *PickCard::FindVisualAt(const PointF &point)
{
    // The card is the target for every point inside it, children included: a press on the
    // title or the preview is a press on the skin.
    return HitTest(point) ? this : nullptr;
}

msimeui::Visual *PickCard::FindFocusableAt(const PointF &point)
{
    // Window dispatches a press to the focusable visual under the cursor. A preview holds a
    // focusable candidate list, which would otherwise swallow every press over it.
    return selectable_ && HitTest(point) ? this : nullptr;
}

bool PickCard::IsFocusable() const
{
    return selectable_;
}

void PickCard::OnFocusChanged(bool focused)
{
    focused_ = focused;
    InvalidateVisual();
}

bool PickCard::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = selectable_ && HitSelf(window_, *this, point);
    return pressed_;
}

bool PickCard::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    if (selectable_ && HitSelf(window_, *this, point))
    {
        // The handler may rebuild the page that owns this card.
        const auto handler = onActivate_;
        if (handler)
            handler();
    }
    return true;
}

void PickCard::OnMouseEnter()
{
    if (!selectable_)
        return;
    hovered_ = true;
    InvalidateVisual();
}

void PickCard::OnMouseLeave()
{
    hovered_ = false;
    pressed_ = false;
    InvalidateVisual();
}

bool PickCard::OnKeyDown(WPARAM key, LPARAM)
{
    if (!selectable_ || (key != VK_RETURN && key != VK_SPACE))
        return false;
    const auto handler = onActivate_;
    if (handler)
        handler();
    return true;
}

HCURSOR PickCard::GetCursor() const
{
    return LoadCursor(nullptr, selectable_ ? IDC_HAND : IDC_ARROW);
}

void PickCard::Render(msimeui::DeviceResources &dr)
{
    FlushCard::Render(dr);
    const Palette &p = CurrentPalette();
    // Same radius and path as FlushCard's own 8px/1px outline, so the two centers match and
    // the corners do not show a double line.
    if (active_)
        StrokeRounded(dr, bounds_, 8.0f, p.accent, 1.5f);
    else if (ShowsFocus())
        StrokeRounded(dr, bounds_, 8.0f, p.borderStrong, 1.5f);
    else if (hovered_ && selectable_)
        StrokeRounded(dr, bounds_, 8.0f, p.accentSoftBorder, 1.5f);
}

// ---------------------------------------------------------------------------------
// AccentButton
// ---------------------------------------------------------------------------------
namespace
{
TextStyle AccentStyle()
{
    TextStyle style;
    style.size = 12.0f;
    style.weight = CORETEXT_FONT_WEIGHT_MEDIUM;
    return style;
}

QUARTZ_COLOR_F Brightness(QUARTZ_COLOR_F color, float factor)
{
    color.r = std::min(color.r * factor, 1.0f);
    color.g = std::min(color.g * factor, 1.0f);
    color.b = std::min(color.b * factor, 1.0f);
    return color;
}
} // namespace

AccentButton::AccentButton(std::wstring text) : text_(std::move(text))
{
}

void AccentButton::SetOnClick(std::function<void()> handler)
{
    onClick_ = std::move(handler);
}

SizeF AccentButton::Measure(const SizeF &availableSize)
{
    // Button size="small": 26px tall, 8px padding.
    const float width = MeasureTextWidth(text_, AccentStyle()) + 16.0f;
    return {std::min(width, availableSize.width), 26.0f};
}

void AccentButton::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void AccentButton::Render(msimeui::DeviceResources &dr)
{
    const Palette &p = CurrentPalette();
    RectF box = bounds_;
    QUARTZ_COLOR_F fill = p.accent;
    if (pressed_ && hovered_)
    {
        box.y += 1.0f;
        fill = Brightness(fill, 0.94f);
    }
    else if (hovered_)
    {
        fill = Brightness(fill, 1.1f);
    }
    FillRounded(dr, box, 4.0f, fill);
    DrawCentered(dr, text_, AccentStyle(), box, Hex(0xFFFFFF));
}

bool AccentButton::OnMouseDown(const POINT &point, WPARAM)
{
    pressed_ = HitSelf(window_, *this, point);
    InvalidateVisual();
    return pressed_;
}

bool AccentButton::OnMouseUp(const POINT &point, WPARAM)
{
    if (!pressed_)
        return false;
    pressed_ = false;
    InvalidateVisual();
    if (HitSelf(window_, *this, point) && onClick_)
    {
        // A handler may tear down the visual that owns onClick_ while it runs.
        const auto handler = onClick_;
        handler();
    }
    return true;
}

void AccentButton::OnMouseEnter()
{
    hovered_ = true;
    InvalidateVisual();
}

void AccentButton::OnMouseLeave()
{
    hovered_ = false;
    pressed_ = false;
    InvalidateVisual();
}

HCURSOR AccentButton::GetCursor() const
{
    return LoadCursor(nullptr, IDC_HAND);
}

// ---------------------------------------------------------------------------------
// PreviewImage
// ---------------------------------------------------------------------------------
PreviewImage::PreviewImage(float maxWidth, float radius) : maxWidth_(maxWidth), radius_(radius)
{
}

void PreviewImage::SetPath(std::wstring path)
{
    if (path == path_)
        return;
    path_ = std::move(path);
    natural_ = ImageFileSize(path_);
    InvalidateMeasure();
    InvalidateVisual();
}

void PreviewImage::SetShadowAlpha(float alpha)
{
    shadowAlpha_ = alpha;
    InvalidateVisual();
}

SizeF PreviewImage::Measure(const SizeF &availableSize)
{
    const float width = std::min(availableSize.width, maxWidth_);
    const float height = natural_.width > 0.0f ? width * natural_.height / natural_.width : 0.0f;
    return {availableSize.width, height};
}

void PreviewImage::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
}

void PreviewImage::Render(msimeui::DeviceResources &dr)
{
    if (natural_.width <= 0.0f)
        return;
    const float width = std::min(bounds_.width, maxWidth_);
    const float height = width * natural_.height / natural_.width;
    const RectF box = {std::round(bounds_.x + (bounds_.width - width) * 0.5f), bounds_.y, width, height};
    // box-shadow: 0 10px 28px
    const msimeui::ShadowPass pass = {14.0f, shadowAlpha_, 0.0f, 10.0f};
    shadow_.Render(dr.GetRenderTarget(), box, radius_, &pass, 1);
    QuartzBitmap *bitmap = CachedBitmap(dr, path_);
    if (!bitmap)
        return;
    const bool clipped = PushRoundedClipLayer(dr, box, radius_);
    AppleRef<QuartzDeviceContext> context;
    if (SUCCEEDED(dr.GetRenderTarget()->QueryInterface(IID_PPV_ARGS(context.GetAddressOf()))))
        context->DrawBitmap(bitmap, ToD2D(box), 1.0f, QUARTZ_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    else
        dr.GetRenderTarget()->DrawBitmap(bitmap, ToD2D(box));
    if (clipped)
        dr.GetRenderTarget()->PopLayer();
}

// ---------------------------------------------------------------------------------
// Screen keyboard / handwriting page
// ---------------------------------------------------------------------------------
VisualPtr BuildPanelPage(PageContext &context, const wchar_t *pageTitle, const wchar_t *rowTitle,
                         const wchar_t *description, const char *openMessage, const char *themePath,
                         const wchar_t *darkImage, const wchar_t *lightImage)
{
    PageBuilder page(pageTitle);
    auto card = std::make_shared<FlushCard>();

    auto open = std::make_shared<AccentButton>(L"打开");
    SettingsModel *model = &context.model;
    const std::string message = openMessage;
    open->SetOnClick([model, message]() { model->Post(message); });
    card->Add(std::make_shared<Band>(std::make_shared<SettingRow>(MakeTitleBlock(rowTitle, description), open),
                                     Thickness{24.0f, 20.0f, 24.0f, 20.0f}));

    auto previewColumn = std::make_shared<Column>(0.0f);
    TextStyle labelStyle;
    labelStyle.size = kFontCaption;
    auto label = std::make_shared<Label>(L"预览", labelStyle, TextRole::Muted);
    label->SetMargin({0.0f, 0.0f, 0.0f, 24.0f});
    previewColumn->Add(label);
    auto image = std::make_shared<PreviewImage>(760.0f, 4.0f);
    previewColumn->Add(image);
    auto preview = std::make_shared<Band>(previewColumn, Thickness{24.0f, 20.0f, 24.0f, 30.0f});
    auto light = std::make_shared<bool>(false);
    preview->SetBackground([light]() { return *light ? Hex(0xE7E7E9) : Rgba(18, 18, 18, 0.28f); });
    preview->SetTopRule([]() { return CurrentPalette().border; });
    card->Add(preview);

    const std::string theme = themePath;
    const std::wstring dark = darkImage;
    const std::wstring lightPath = lightImage;
    std::weak_ptr<PreviewImage> weakImage = image;
    std::weak_ptr<Band> weakPreview = preview;
    auto sync = [model, theme, dark, lightPath, light, weakImage, weakPreview]() {
        *light = ResolveSurfaceLight(*model, theme.c_str());
        if (auto img = weakImage.lock())
        {
            img->SetPath(AssetPath(*light ? lightPath : dark));
            img->SetShadowAlpha(*light ? 0.18f : 0.32f);
        }
        if (auto band = weakPreview.lock())
            band->InvalidateVisual();
    };
    sync();
    context.OnConfig(sync);
    page.AddRaw(card);
    return page.Build();
}
} // namespace skinpreview
} // namespace native_settings
