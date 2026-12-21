#include "settings/native/native_color_picker.h"

#include "settings/native/native_settings_pages.h"
#include "settings/native/native_settings_theme.h"

#include "msimeui/Controls.h"
#include "msimeui/Scene.h"
#include "msimeui/Window.h"
#include "msimeui/apple/AppleRef.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace native_settings
{
namespace
{
using msimeui::apple::AppleRef;

// ---------------------------------------------------------------------------------
// CSS color parsing / HSV / formatting, mirroring the design's colorNormalizeHex,
// colorParse, colorRgbToHsv, colorHsvToRgb and colorDraftText.
// ---------------------------------------------------------------------------------
struct ColorRgba
{
    int r = 0;
    int g = 0;
    int b = 0;
    float a = 1.0f;
};

std::string TrimAscii(const std::string &text)
{
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0)
        ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0)
        --end;
    return text.substr(begin, end - begin);
}

std::string LowerAscii(std::string text)
{
    for (char &ch : text)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return text;
}

int HexValue(char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

bool ParseFloatToken(const std::string &token, double &value)
{
    if (token.empty())
        return false;
    char *end = nullptr;
    value = std::strtod(token.c_str(), &end);
    return end != token.c_str() && *end == '\0' && std::isfinite(value);
}

bool ParseColorText(const std::string &text, ColorRgba &out)
{
    const std::string value = TrimAscii(text);
    if (const size_t open = value.find('('); open != std::string::npos && value.back() == ')')
    {
        const std::string prefix = LowerAscii(value.substr(0, open));
        if (prefix != "rgb" && prefix != "rgba")
            return false;
        std::string inner = value.substr(open + 1, value.size() - open - 2);
        for (char &ch : inner)
        {
            if (ch == ',' || ch == '/')
                ch = ' ';
        }
        std::istringstream stream(inner);
        std::vector<std::string> tokens;
        for (std::string token; stream >> token;)
            tokens.push_back(std::move(token));
        if (tokens.size() != 3 && tokens.size() != 4)
            return false;
        double channel[3] = {};
        for (size_t i = 0; i < 3; ++i)
        {
            if (!ParseFloatToken(tokens[i], channel[i]))
                return false;
        }
        double alpha = 1.0;
        if (tokens.size() == 4)
        {
            const bool percent = !tokens[3].empty() && tokens[3].back() == '%';
            std::string token = percent ? tokens[3].substr(0, tokens[3].size() - 1) : tokens[3];
            if (!ParseFloatToken(token, alpha))
                return false;
            if (percent)
                alpha /= 100.0;
            if (!std::isfinite(alpha))
                alpha = 1.0;
        }
        auto channelByte = [](double v) {
            return static_cast<int>(std::lround(std::clamp(v, 0.0, 255.0)));
        };
        out.r = channelByte(channel[0]);
        out.g = channelByte(channel[1]);
        out.b = channelByte(channel[2]);
        out.a = static_cast<float>(std::clamp(alpha, 0.0, 1.0));
        return true;
    }

    std::string hex = LowerAscii(value);
    if (hex.empty() || hex.front() != '#')
        return false;
    hex.erase(hex.begin());
    for (char ch : hex)
    {
        if (HexValue(ch) < 0)
            return false;
    }
    if (hex.size() == 3 || hex.size() == 4)
    {
        std::string expanded;
        expanded.reserve(hex.size() * 2);
        for (char ch : hex)
            expanded.append(2, ch);
        hex = std::move(expanded);
    }
    if (hex.size() != 6 && hex.size() != 8)
        return false;
    out.r = HexValue(hex[0]) * 16 + HexValue(hex[1]);
    out.g = HexValue(hex[2]) * 16 + HexValue(hex[3]);
    out.b = HexValue(hex[4]) * 16 + HexValue(hex[5]);
    out.a = hex.size() == 8 ? static_cast<float>(HexValue(hex[6]) * 16 + HexValue(hex[7])) / 255.0f : 1.0f;
    return true;
}

struct Hsv
{
    float h = 0.0f;
    float s = 0.0f;
    float v = 0.0f;
};

Hsv RgbToHsv(int r, int g, int b)
{
    const float rn = static_cast<float>(r) / 255.0f;
    const float gn = static_cast<float>(g) / 255.0f;
    const float bn = static_cast<float>(b) / 255.0f;
    const float maxValue = std::max({rn, gn, bn});
    const float minValue = std::min({rn, gn, bn});
    const float delta = maxValue - minValue;
    float h = 0.0f;
    if (delta != 0.0f)
    {
        if (maxValue == rn)
            h = std::fmod((gn - bn) / delta, 6.0f);
        else if (maxValue == gn)
            h = (bn - rn) / delta + 2.0f;
        else
            h = (rn - gn) / delta + 4.0f;
        h *= 60.0f;
        if (h < 0.0f)
            h += 360.0f;
    }
    Hsv out;
    out.h = h;
    out.s = maxValue == 0.0f ? 0.0f : delta / maxValue;
    out.v = maxValue;
    return out;
}

struct Rgb
{
    int r = 0;
    int g = 0;
    int b = 0;
};

Rgb HsvToRgb(float h, float s, float v)
{
    h = std::fmod(h, 360.0f);
    if (h < 0.0f)
        h += 360.0f;
    s = std::clamp(s, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);
    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h < 60.0f)
    {
        r = c;
        g = x;
    }
    else if (h < 120.0f)
    {
        r = x;
        g = c;
    }
    else if (h < 180.0f)
    {
        g = c;
        b = x;
    }
    else if (h < 240.0f)
    {
        g = x;
        b = c;
    }
    else if (h < 300.0f)
    {
        r = x;
        b = c;
    }
    else
    {
        r = c;
        b = x;
    }
    return {static_cast<int>(std::lround((r + m) * 255.0f)), static_cast<int>(std::lround((g + m) * 255.0f)),
            static_cast<int>(std::lround((b + m) * 255.0f))};
}

std::string FormatHex(int r, int g, int b)
{
    char buffer[8] = {};
    auto channel = [](int value) { return std::clamp(value, 0, 255); };
    std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", channel(r), channel(g), channel(b));
    return buffer;
}

// JavaScript String(Math.round(a * 100) / 100): 0.5 -> "0.5", 0.33 -> "0.33", 0 -> "0".
std::string FormatAlpha(float alpha)
{
    const double value = std::round(std::clamp(alpha, 0.0f, 1.0f) * 100.0) / 100.0;
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.2f", value);
    std::string text = buffer;
    if (text.find('.') != std::string::npos)
    {
        while (!text.empty() && text.back() == '0')
            text.pop_back();
        if (!text.empty() && text.back() == '.')
            text.pop_back();
    }
    return text;
}

std::string FormatRgba(int r, int g, int b, float alpha)
{
    return "rgba(" + std::to_string(r) + "," + std::to_string(g) + "," + std::to_string(b) + "," +
           FormatAlpha(alpha) + ")";
}

std::string CssFromColor(const ColorRgba &color)
{
    if (color.a >= 0.999f)
        return FormatHex(color.r, color.g, color.b);
    return FormatRgba(color.r, color.g, color.b, color.a);
}

std::string CssFromHsv(const Hsv &hsv, float alpha)
{
    const Rgb rgb = HsvToRgb(hsv.h, hsv.s, hsv.v);
    return CssFromColor({rgb.r, rgb.g, rgb.b, alpha});
}

std::string DraftFromHsv(const Hsv &hsv, float alpha, const std::string &format)
{
    const Rgb rgb = HsvToRgb(hsv.h, hsv.s, hsv.v);
    if (format == "hex")
    {
        std::string text = FormatHex(rgb.r, rgb.g, rgb.b);
        for (char &ch : text)
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        return text;
    }
    return FormatRgba(rgb.r, rgb.g, rgb.b, alpha);
}

QUARTZ_COLOR_F ColorToQuartz(const ColorRgba &color)
{
    return {static_cast<float>(color.r) / 255.0f, static_cast<float>(color.g) / 255.0f,
            static_cast<float>(color.b) / 255.0f, color.a};
}

ColorRgba QuartzToColor(const QUARTZ_COLOR_F &color)
{
    auto channel = [](float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return {channel(color.r), channel(color.g), channel(color.b), std::clamp(color.a, 0.0f, 1.0f)};
}

QUARTZ_COLOR_F RgbaF(const ColorRgba &color)
{
    return {color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a};
}

// CSS `colorToCss` with a QUARTZ_COLOR_F channel representation.
std::string QuartzCss(const QUARTZ_COLOR_F &color)
{
    return CssFromColor(QuartzToColor(color));
}

void InitializeStateFromRgba(ColorPickerState &state, const ColorRgba &color)
{
    const Hsv next = RgbToHsv(color.r, color.g, color.b);
    state.h = next.h;
    state.s = next.s;
    state.v = next.v;
    state.alpha = color.a;
    state.draft = Widen(DraftFromHsv({state.h, state.s, state.v}, state.alpha, state.format));
    state.lastCss = CssFromColor(color);
}

// ---------------------------------------------------------------------------------
// Gradient bitmaps (BGRA premultiplied, created at the target's pixel density).
// ---------------------------------------------------------------------------------
bool PushRoundedClip(msimeui::DeviceResources &dr, const RectF &rect, float radius)
{
    QuartzRenderTarget *target = dr.GetRenderTarget();
    if (!target)
        return false;
    AppleRef<QuartzFactory> factory;
    target->GetFactory(factory.GetAddressOf());
    AppleRef<QuartzRoundedRectangleGeometry> geometry;
    AppleRef<QuartzLayer> layer;
    if (!factory ||
        FAILED(factory->CreateRoundedRectangleGeometry(
            Quartz::RoundedRect(ToD2D(rect), radius, radius), geometry.GetAddressOf())) ||
        FAILED(target->CreateLayer(nullptr, layer.GetAddressOf())))
        return false;
    target->PushLayer(Quartz::LayerParameters(Quartz::InfiniteRect(), geometry.Get(),
                                              QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE, Quartz::IdentityMatrix(), 1.0f,
                                              nullptr, QUARTZ_LAYER_OPTIONS_INITIALIZE_FOR_CLEARTYPE),
                      layer.Get());
    return true;
}

template <typename Sampler>
AppleRef<QuartzBitmap> MakeGradientBitmap(QuartzRenderTarget *target, const RectF &dest, float dpi, Sampler &&sample)
{
    if (!target)
        return {};
    const float scale = dpi / 96.0f;
    const UINT32 width = std::max<UINT32>(1, static_cast<UINT32>(std::lround(dest.width * scale)));
    const UINT32 height = std::max<UINT32>(1, static_cast<UINT32>(std::lround(dest.height * scale)));
    std::vector<BYTE> pixels(static_cast<size_t>(width) * height * 4);
    for (UINT32 y = 0; y < height; ++y)
    {
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
        for (UINT32 x = 0; x < width; ++x)
        {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            const ColorRgba color = sample(u, v);
            BYTE *pixel = &pixels[(static_cast<size_t>(y) * width + x) * 4];
            pixel[0] = static_cast<BYTE>(std::clamp(color.b, 0, 255));
            pixel[1] = static_cast<BYTE>(std::clamp(color.g, 0, 255));
            pixel[2] = static_cast<BYTE>(std::clamp(color.r, 0, 255));
            pixel[3] = static_cast<BYTE>(std::lround(std::clamp(color.a, 0.0f, 1.0f) * 255.0f));
        }
    }
    AppleRef<QuartzBitmap> bitmap;
    const QUARTZ_SIZE_U size{width, height};
    const QUARTZ_BITMAP_PROPERTIES properties =
        Quartz::BitmapProperties(Quartz::PixelFormat(QUARTZ_FORMAT_B8G8R8A8_UNORM, QUARTZ_ALPHA_MODE_PREMULTIPLIED),
                                 dpi, dpi);
    if (FAILED(target->CreateBitmap(size, pixels.data(), width * 4, properties, bitmap.GetAddressOf())))
        return {};
    return bitmap;
}

Rgb HueGradientColor(float ratio)
{
    static constexpr struct
    {
        float at;
        int r, g, b;
    } kStops[] = {{0.0f, 255, 0, 0},    {0.17f, 255, 255, 0}, {0.33f, 0, 255, 0},
                  {0.50f, 0, 255, 255}, {0.67f, 0, 0, 255},   {0.83f, 255, 0, 255},
                  {1.0f, 255, 0, 0}};
    ratio = std::clamp(ratio, 0.0f, 1.0f);
    for (size_t i = 1; i < std::size(kStops); ++i)
    {
        if (ratio <= kStops[i].at)
        {
            const float t = (ratio - kStops[i - 1].at) / (kStops[i].at - kStops[i - 1].at);
            auto mix = [t](int a, int b) { return static_cast<int>(std::lround(a + (b - a) * t)); };
            return {mix(kStops[i - 1].r, kStops[i].r), mix(kStops[i - 1].g, kStops[i].g),
                    mix(kStops[i - 1].b, kStops[i].b)};
        }
    }
    return {255, 0, 0};
}

void DrawBitmapClipped(msimeui::DeviceResources &dr, QuartzBitmap *bitmap, const RectF &rect, float radius)
{
    QuartzRenderTarget *target = dr.GetRenderTarget();
    if (!target || !bitmap)
        return;
    const bool clipped = PushRoundedClip(dr, rect, radius);
    target->DrawBitmap(bitmap, ToD2D(rect), 1.0f, QUARTZ_BITMAP_INTERPOLATION_MODE_LINEAR);
    if (clipped)
        target->PopLayer();
}

} // namespace

// ---------------------------------------------------------------------------------
// Swatch button (36×28, elevation-base, neutral-faded border, 30×20 color chip).
// ---------------------------------------------------------------------------------
class ColorSwatch final : public msimeui::Visual
{
  public:
    void SetColor(const QUARTZ_COLOR_F &color)
    {
        color_ = color;
        InvalidateVisual();
    }

    void SetExpanded(bool expanded)
    {
        if (expanded_ == expanded)
            return;
        expanded_ = expanded;
        InvalidateVisual();
    }

    bool IsExpanded() const
    {
        return expanded_;
    }

    void SetOnClick(std::function<void()> handler)
    {
        onClick_ = std::move(handler);
    }

    SizeF Measure(const SizeF &) override
    {
        return {36.0f, 28.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 6.0f, p.bgElevationBase);
        const QUARTZ_COLOR_F border = expanded_ ? p.borderPrimary : (hovered_ ? p.borderNeutral : p.borderNeutralFaded);
        StrokeRounded(dr, bounds_, 6.0f, border, CssBorder());
        const float b = CssBorder();
        const RectF chip = {bounds_.x + b + 2.0f, bounds_.y + b + 3.0f, bounds_.width - 2.0f * (b + 2.0f),
                            bounds_.height - 2.0f * (b + 3.0f)};
        FillRounded(dr, chip, 3.0f, color_);
        StrokeRounded(dr, chip, 3.0f, Rgba(0, 0, 0, 0.12f), CssBorder());
    }

    bool OnMouseDown(const POINT &, WPARAM) override
    {
        pressed_ = true;
        return true;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (window_ && HitTest(window_->ClientPixelsToDips(point)) && onClick_)
        {
            const auto handler = onClick_;
            handler();
        }
        return true;
    }

    void OnMouseEnter() override
    {
        hovered_ = true;
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        pressed_ = false;
        InvalidateVisual();
    }

    bool KeepsPopupsOpenOnClick() const override
    {
        return expanded_;
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, IDC_HAND);
    }

  private:
    QUARTZ_COLOR_F color_ = Hex(0xE9E8E8);
    std::function<void()> onClick_;
    bool expanded_ = false;
    bool hovered_ = false;
    bool pressed_ = false;
};

// ---------------------------------------------------------------------------------
// Picker content (204×170 inside the 1px border + 9px padding).
// ---------------------------------------------------------------------------------
class ColorPickerContent final : public msimeui::Visual
{
  public:
    using ChangeHandler = std::function<void(const QUARTZ_COLOR_F &color, const std::string &css)>;

    ColorPickerContent(std::shared_ptr<ColorPickerState> state, ChangeHandler onChanged)
        : state_(std::move(state)), onChanged_(std::move(onChanged))
    {
        box_ = std::make_shared<msimeui::TextBox>(26.0f, L"");
        box_->SetChromeVisible(false);
        box_->SetFontSize(10.5f);
        box_->SetPlaceholderFontSize(10.5f);
        ApplyAppearance();
        box_->SetText(state_->draft);
        box_->SetOnTextChanged([this](const std::wstring &text) {
            state_->draft = text;
            const std::string raw = Narrow(text);
            ColorRgba parsed;
            if (!ParseColorText(raw, parsed))
                return;
            const Hsv next = RgbToHsv(parsed.r, parsed.g, parsed.b);
            state_->h = (next.s == 0.0f || next.v == 0.0f) ? state_->h : next.h;
            state_->s = next.s;
            state_->v = next.v;
            state_->alpha = parsed.a;
            const std::string trimmed = TrimAscii(raw);
            const std::string lowered = LowerAscii(trimmed);
            const bool rgba = lowered.rfind("rgb(", 0) == 0 || lowered.rfind("rgba(", 0) == 0;
            state_->format = rgba ? "rgba" : "hex";
            state_->draft = Widen(DraftFromHsv({state_->h, state_->s, state_->v}, state_->alpha, state_->format));
            Emit();
        });
        box_->SetOnFocusChanged([this](bool focused) {
            if (!focused)
                ResetDraft();
            InvalidateVisual();
        });
        box_->SetOnSubmit([this]() {
            if (window_)
                window_->FocusVisual(nullptr);
        });
    }

    std::shared_ptr<msimeui::TextBox> CodeBox() const
    {
        return box_;
    }

    void ApplyAppearance()
    {
        const Palette &p = CurrentPalette();
        appliedLight_ = p.light;
        msimeui::TextBox::Appearance appearance;
        appearance.cornerRadius = 5.0f;
        appearance.borderWidth = CssBorder();
        appearance.paddingX = 7.0f;
        appearance.paddingY = 4.0f;
        appearance.fill = p.bgElevationBase;
        appearance.border = p.borderNeutralFaded;
        appearance.focusBorder = p.borderPrimary;
        appearance.text = p.fgNeutral;
        appearance.selection = WithAlpha(p.bgPrimary, 0.3f);
        appearance.placeholder = p.fgNeutralFaded;
        appearance.fontFamily = L"Consolas";
        appearance.letterSpacing = 0.01f * 10.5f;
        box_->SetAppearance(appearance);
    }

    void SyncFromState()
    {
        if (box_ && !box_->IsFocused() && box_->GetText() != state_->draft)
            box_->SetText(state_->draft);
        InvalidateVisual();
    }

    SizeF Measure(const SizeF &) override
    {
        return {204.0f, 170.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const RectF code = CodeRect();
        box_->MeasureInLayout({code.width, code.height});
        box_->ArrangeInLayout(code);
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (appliedLight_ != CurrentPalette().light)
            ApplyAppearance();
        const Palette &p = CurrentPalette();
        const RectF plane = PlaneRect();
        const RectF hue = HueRect();
        const RectF alphaTrack = AlphaTrackRect();
        const RectF alphaRow = AlphaRowRect();
        const RectF foot = FootRect();

        EnsureBitmaps(dr, plane, hue, alphaTrack);
        DrawBitmapClipped(dr, planeBitmap_.Get(), plane, 6.0f);
        StrokeRounded(dr, plane, 6.0f, Rgba(0, 0, 0, 0.06f), CssBorder());
        DrawBitmapClipped(dr, hueBitmap_.Get(), hue, 5.0f);
        StrokeRounded(dr, hue, 5.0f, Rgba(0, 0, 0, 0.06f), CssBorder());
        DrawBitmapClipped(dr, alphaBitmap_.Get(), alphaTrack, 5.0f);
        StrokeRounded(dr, alphaTrack, 5.0f, Rgba(0, 0, 0, 0.06f), CssBorder());

        const Rgb rgb = HsvToRgb(state_->h, state_->s, state_->v);
        // Plane thumb: 12×12, 2px white ring only (transparent center).
        DrawThumb(dr, {plane.x + std::clamp(state_->s, 0.0f, 1.0f) * plane.width,
                       plane.y + (1.0f - std::clamp(state_->v, 0.0f, 1.0f)) * plane.height},
                  6.0f, {0, 0, 0, 0.0f});
        // Hue thumb: 14×14, hsl(h 100% 50%) fill and white ring.
        const Rgb hsl = HsvToRgb(state_->h, 1.0f, 1.0f);
        DrawThumb(dr, {hue.x + std::clamp(state_->h / 360.0f, 0.0f, 1.0f) * hue.width,
                       hue.y + hue.height * 0.5f},
                  7.0f, {hsl.r, hsl.g, hsl.b, 1.0f});
        // Alpha thumb: 14×14, opaque rgb fill and white ring.
        DrawThumb(dr, {alphaTrack.x + std::clamp(state_->alpha, 0.0f, 1.0f) * alphaTrack.width,
                       alphaTrack.y + alphaTrack.height * 0.5f},
                  7.0f, {rgb.r, rgb.g, rgb.b, 1.0f});

        TextStyle alphaStyle = ControlStyle();
        alphaStyle.size = 10.5f;
        alphaStyle.lineHeight = 1.0f;
        alphaStyle.family = SystemFontFamily();
        const std::wstring alphaText =
            std::to_wstring(static_cast<int>(std::lround(std::clamp(state_->alpha, 0.0f, 1.0f) * 100.0f))) + L"%";
        const float alphaWidth = MeasureTextWidth(alphaText, alphaStyle);
        DrawTextInRect(dr, alphaText, alphaStyle,
                       {bounds_.x + bounds_.width - alphaWidth, alphaRow.y, alphaWidth, alphaRow.height},
                       p.fgNeutralFaded, false);

        // Format toggle group.
        const float formatWidth = FormatGroupWidth();
        const RectF group = {foot.x, foot.y, formatWidth, 26.0f};
        FillRounded(dr, group, 6.0f, p.bgNeutralFaded);
        const TextStyle formatStyle = FormatButtonStyle();
        const float hexWidth = FormatButtonWidth(L"HEX", formatStyle);
        const float rgbaWidth = FormatButtonWidth(L"RGBA", formatStyle);
        const RectF hexButton = {group.x + 2.0f, group.y + 2.0f, hexWidth, 22.0f};
        const RectF rgbaButton = {hexButton.x + hexWidth + 2.0f, group.y + 2.0f, rgbaWidth, 22.0f};
        DrawFormatButton(dr, hexButton, L"HEX", formatStyle, state_->format == "hex", hoveredFormat_ == 0);
        DrawFormatButton(dr, rgbaButton, L"RGBA", formatStyle, state_->format == "rgba", hoveredFormat_ == 1);

        // Code field chrome; the TextBox draws the text itself.
        const RectF code = CodeRect();
        FillRounded(dr, code, 5.0f, p.bgElevationBase);
        const bool focused = box_->IsFocused();
        StrokeRounded(dr, code, 5.0f, focused ? p.borderPrimary : p.borderNeutralFaded, CssBorder());
        if (focused)
            StrokeRounded(dr, Inflate(code, CssBorder()), 5.0f + CssBorder(), WithAlpha(p.borderPrimary, 0.35f),
                          CssBorder());
        box_->Render(dr);
    }

    void Attach(msimeui::Window *window) override
    {
        msimeui::Visual::Attach(window);
        box_->Attach(window);
        // TextBox::SetText before Attach has no editor yet; apply the initial draft now.
        box_->SetText(state_->draft);
    }

    msimeui::Visual *FindVisualAt(const PointF &point) override
    {
        if (!HitTest(point))
            return nullptr;
        if (box_->HitTest(point))
            return box_.get();
        return this;
    }

    msimeui::Visual *FindFocusableAt(const PointF &point) override
    {
        if (!HitTest(point))
            return nullptr;
        if (box_->HitTest(point))
            return box_->FindFocusableAt(point);
        return nullptr;
    }

    bool HitTest(const PointF &point) const override
    {
        return Contains(bounds_, point);
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        if (!window_)
            return false;
        const PointF dip = window_->ClientPixelsToDips(point);
        lastPoint_ = dip;
        if (Contains(PlaneRect(), dip))
        {
            dragging_ = Drag::Plane;
            UpdatePlane(dip);
            return true;
        }
        if (Contains(HueRect(), dip))
        {
            dragging_ = Drag::Hue;
            UpdateHue(dip);
            return true;
        }
        if (Contains(AlphaTrackRect(), dip))
        {
            dragging_ = Drag::Alpha;
            UpdateAlpha(dip);
            return true;
        }
        const int formatButton = HitFormatButton(dip);
        if (formatButton >= 0)
        {
            pressedFormat_ = formatButton;
            InvalidateVisual();
            return true;
        }
        return true;
    }

    bool OnMouseMove(const POINT &point, WPARAM) override
    {
        if (!window_)
            return false;
        const PointF dip = window_->ClientPixelsToDips(point);
        lastPoint_ = dip;
        if (dragging_ == Drag::Plane)
            UpdatePlane(dip);
        else if (dragging_ == Drag::Hue)
            UpdateHue(dip);
        else if (dragging_ == Drag::Alpha)
            UpdateAlpha(dip);
        else
        {
            const int hover = HitFormatButton(dip);
            if (hover != hoveredFormat_)
            {
                hoveredFormat_ = hover;
                InvalidateVisual();
            }
        }
        UpdateCursor();
        return true;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!window_)
            return false;
        const PointF dip = window_->ClientPixelsToDips(point);
        lastPoint_ = dip;
        if (dragging_ == Drag::Plane)
            UpdatePlane(dip);
        else if (dragging_ == Drag::Hue)
            UpdateHue(dip);
        else if (dragging_ == Drag::Alpha)
            UpdateAlpha(dip);
        dragging_ = Drag::None;
        if (pressedFormat_ >= 0)
        {
            const int pressed = pressedFormat_;
            pressedFormat_ = -1;
            if (HitFormatButton(dip) == pressed)
            {
                const std::string next = pressed == 0 ? "hex" : "rgba";
                if (next != state_->format)
                {
                    state_->format = next;
                    state_->draft = Widen(DraftFromHsv({state_->h, state_->s, state_->v}, state_->alpha,
                                                       state_->format));
                    box_->SetText(state_->draft);
                }
            }
            InvalidateVisual();
        }
        UpdateCursor();
        return true;
    }

    void OnMouseLeave() override
    {
        if (hoveredFormat_ != -1)
        {
            hoveredFormat_ = -1;
            InvalidateVisual();
        }
    }

    HCURSOR GetCursor() const override
    {
        switch (cursorKind_)
        {
        case CursorKind::Crosshair:
            return LoadCursor(nullptr, IDC_CROSS);
        case CursorKind::Hand:
            return LoadCursor(nullptr, IDC_HAND);
        default:
            return LoadCursor(nullptr, IDC_ARROW);
        }
    }

  private:
    enum class Drag
    {
        None,
        Plane,
        Hue,
        Alpha,
    };
    enum class CursorKind
    {
        Arrow,
        Crosshair,
        Hand,
    };

    RectF PlaneRect() const
    {
        return {bounds_.x, bounds_.y, bounds_.width, 92.0f};
    }
    RectF HueRect() const
    {
        const RectF plane = PlaneRect();
        return {bounds_.x, plane.y + plane.height + 8.0f, bounds_.width, 10.0f};
    }
    RectF AlphaRowRect() const
    {
        const RectF hue = HueRect();
        return {bounds_.x, hue.y + hue.height + 8.0f, bounds_.width, 18.0f};
    }
    RectF AlphaTrackRect() const
    {
        const RectF row = AlphaRowRect();
        return {row.x, row.y + 4.0f, row.width - 38.0f, 10.0f};
    }
    RectF FootRect() const
    {
        const RectF row = AlphaRowRect();
        return {bounds_.x, row.y + row.height + 8.0f, bounds_.width, 26.0f};
    }
    static TextStyle FormatButtonStyle()
    {
        TextStyle style = ControlStyle();
        style.size = 10.0f;
        style.lineHeight = 1.0f;
        style.weight = kWeightMedium;
        style.family = SystemFontFamily();
        return style;
    }
    float FormatButtonWidth(const std::wstring &text, const TextStyle &style) const
    {
        return MeasureTextWidth(text, style) + 10.0f;
    }
    float FormatGroupWidth() const
    {
        const TextStyle style = FormatButtonStyle();
        return 4.0f + FormatButtonWidth(L"HEX", style) + 2.0f + FormatButtonWidth(L"RGBA", style);
    }
    RectF CodeRect() const
    {
        const RectF foot = FootRect();
        const float formatWidth = FormatGroupWidth();
        return {foot.x + formatWidth + 6.0f, foot.y, foot.width - formatWidth - 6.0f, 26.0f};
    }
    RectF FormatButtonRect(int index) const
    {
        const RectF foot = FootRect();
        const TextStyle style = FormatButtonStyle();
        const float hexWidth = FormatButtonWidth(L"HEX", style);
        if (index == 0)
            return {foot.x + 2.0f, foot.y + 2.0f, hexWidth, 22.0f};
        return {foot.x + 2.0f + hexWidth + 2.0f, foot.y + 2.0f, FormatButtonWidth(L"RGBA", style), 22.0f};
    }
    int HitFormatButton(const PointF &point) const
    {
        if (Contains(FormatButtonRect(0), point))
            return 0;
        if (Contains(FormatButtonRect(1), point))
            return 1;
        return -1;
    }

    void DrawFormatButton(msimeui::DeviceResources &dr, const RectF &rect, const std::wstring &label,
                          const TextStyle &style, bool active, bool hovered)
    {
        const Palette &p = CurrentPalette();
        if (active)
        {
            CssShadow shadow{0.0f, 1.0f, 2.0f, 0.0f, Rgba(0, 0, 0, 0.08f)};
            activeShadow_.Render(dr, rect, 4.0f, &shadow, 1);
            FillRounded(dr, rect, 4.0f, p.bgElevationBase);
        }
        const QUARTZ_COLOR_F color = active || hovered ? p.fgNeutral : p.fgNeutralFaded;
        DrawTextInRect(dr, label, style, rect, color, true);
    }

    void DrawThumb(msimeui::DeviceResources &dr, PointF center, float radius, const ColorRgba &fill)
    {
        QuartzRenderTarget *target = dr.GetRenderTarget();
        if (!target)
            return;
        const bool large = radius > 6.0f;
        if (fill.a > 0.0f)
        {
            const RectF box = {center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f};
            CssShadow layers[] = {
                {0.0f, 0.0f, 0.0f, 1.0f, Rgba(0, 0, 0, large ? 0.20f : 0.24f)},
                {0.0f, 1.0f, large ? 2.0f : 3.0f, 0.0f, Rgba(0, 0, 0, large ? 0.25f : 0.30f)},
            };
            thumbShadow_.Render(dr, box, radius, layers, 2);
            if (QuartzSolidColorBrush *brush = dr.GetSolidColorBrush(RgbaF(fill)))
                target->FillEllipse(Quartz::Ellipse(Quartz::Point2F(center.x, center.y), radius, radius), brush);
        }
        else
        {
            // Plane thumb has a transparent center: outer box-shadow is clipped to outside the
            // border-box, so paint it as thin rings just outside the 12×12 circle.
            if (QuartzSolidColorBrush *outer = dr.GetSolidColorBrush(Rgba(0, 0, 0, 0.24f)))
                target->DrawEllipse(Quartz::Ellipse(Quartz::Point2F(center.x, center.y), radius + 0.5f, radius + 0.5f),
                                    outer, 1.0f);
            if (QuartzSolidColorBrush *soft = dr.GetSolidColorBrush(Rgba(0, 0, 0, 0.12f)))
                target->DrawEllipse(Quartz::Ellipse(Quartz::Point2F(center.x, center.y + 0.8f), radius + 1.6f,
                                                   radius + 1.6f),
                                    soft, 1.2f);
        }
        if (QuartzSolidColorBrush *white = dr.GetSolidColorBrush(Quartz::ColorF(1.0f, 1.0f, 1.0f)))
            target->DrawEllipse(Quartz::Ellipse(Quartz::Point2F(center.x, center.y), radius - 1.0f, radius - 1.0f),
                                white, 2.0f);
    }

    void Emit()
    {
        const Rgb rgb = HsvToRgb(state_->h, state_->s, state_->v);
        const ColorRgba rgba{rgb.r, rgb.g, rgb.b, state_->alpha};
        const std::string css = CssFromColor(rgba);
        state_->lastCss = css;
        state_->draft = Widen(DraftFromHsv({state_->h, state_->s, state_->v}, state_->alpha, state_->format));
        // Never rewrite the editor from inside its own text-changed callback; while it is
        // focused it keeps the raw draft and normalizes on blur.
        if (!box_->IsFocused() && box_->GetText() != state_->draft)
            box_->SetText(state_->draft);
        InvalidateVisual();
        if (onChanged_)
        {
            const auto handler = onChanged_;
            handler(ColorToQuartz(rgba), css);
        }
    }

    void UpdatePlane(const PointF &point)
    {
        const RectF plane = PlaneRect();
        const float s = std::clamp((point.x - plane.x) / std::max(plane.width, 1.0f), 0.0f, 1.0f);
        const float v = 1.0f - std::clamp((point.y - plane.y) / std::max(plane.height, 1.0f), 0.0f, 1.0f);
        state_->s = s;
        state_->v = v;
        Emit();
    }

    void UpdateHue(const PointF &point)
    {
        const RectF hue = HueRect();
        const float ratio = std::clamp((point.x - hue.x) / std::max(hue.width, 1.0f), 0.0f, 1.0f);
        state_->h = ratio * 360.0f;
        Emit();
    }

    void UpdateAlpha(const PointF &point)
    {
        const RectF track = AlphaTrackRect();
        const float ratio = std::clamp((point.x - track.x) / std::max(track.width, 1.0f), 0.0f, 1.0f);
        state_->alpha = static_cast<float>(std::round(ratio * 100.0f)) / 100.0f;
        Emit();
    }

    void ResetDraft()
    {
        const std::wstring draft = Widen(DraftFromHsv({state_->h, state_->s, state_->v}, state_->alpha, state_->format));
        state_->draft = draft;
        if (box_->GetText() != draft)
            box_->SetText(draft);
        InvalidateVisual();
    }

    void UpdateCursor()
    {
        CursorKind next = CursorKind::Arrow;
        if (dragging_ == Drag::Plane || Contains(PlaneRect(), lastPoint_))
            next = CursorKind::Crosshair;
        else if (Contains(HueRect(), lastPoint_) || Contains(AlphaTrackRect(), lastPoint_) ||
                 HitFormatButton(lastPoint_) >= 0)
            next = CursorKind::Hand;
        if (next != cursorKind_ && window_)
        {
            cursorKind_ = next;
            SetCursor(GetCursor());
        }
        else
        {
            cursorKind_ = next;
        }
    }

    void EnsureBitmaps(msimeui::DeviceResources &dr, const RectF &plane, const RectF &hue, const RectF &alpha)
    {
        QuartzRenderTarget *target = dr.GetRenderTarget();
        const float dpi = window_ ? window_->GetDpi() : 96.0f;
        if (!target)
            return;
        if (bitmapTarget_ != target || bitmapDpi_ != dpi)
        {
            bitmapTarget_ = target;
            bitmapDpi_ = dpi;
            planeBitmap_ = nullptr;
            hueBitmap_ = nullptr;
            alphaBitmap_ = nullptr;
        }
        const bool light = CurrentPalette().light;
        if (!planeBitmap_ || cachedPlaneHue_ != state_->h || cachedPlaneLight_ != light)
        {
            cachedPlaneHue_ = state_->h;
            cachedPlaneLight_ = light;
            planeBitmap_ = MakeGradientBitmap(target, plane, dpi, [this](float u, float v) {
                const Rgb rgb = HsvToRgb(state_->h, u, 1.0f - v);
                return ColorRgba{rgb.r, rgb.g, rgb.b, 1.0f};
            });
        }
        if (!hueBitmap_)
        {
            hueBitmap_ = MakeGradientBitmap(target, hue, dpi, [](float u, float) {
                const Rgb rgb = HueGradientColor(u);
                return ColorRgba{rgb.r, rgb.g, rgb.b, 1.0f};
            });
        }
        const Rgb rgb = HsvToRgb(state_->h, state_->s, state_->v);
        if (!alphaBitmap_ || cachedAlphaR_ != rgb.r || cachedAlphaG_ != rgb.g || cachedAlphaB_ != rgb.b ||
            cachedAlphaLight_ != light || cachedAlphaWidth_ != alpha.width)
        {
            cachedAlphaR_ = rgb.r;
            cachedAlphaG_ = rgb.g;
            cachedAlphaB_ = rgb.b;
            cachedAlphaLight_ = light;
            cachedAlphaWidth_ = alpha.width;
            const QUARTZ_COLOR_F background = CurrentPalette().bgElevationOverlay;
            alphaBitmap_ = MakeGradientBitmap(target, alpha, dpi, [&](float u, float v) {
                // repeating-conic-gradient(rgba(127,127,127,.25) 0% 25%, transparent 0% 50%) 8px tile,
                // background-position 50% 50%; then the linear-gradient from transparent to opaque.
                const float offsetX = (alpha.width - 8.0f) * 0.5f;
                const float offsetY = (alpha.height - 8.0f) * 0.5f;
                const float px = u * alpha.width - offsetX;
                const float py = v * alpha.height - offsetY;
                const float tx = px - std::floor(px / 8.0f) * 8.0f;
                const float ty = py - std::floor(py / 8.0f) * 8.0f;
                const bool grayQuadrant = (tx >= 4.0f) != (ty > 4.0f);
                float baseR = background.r;
                float baseG = background.g;
                float baseB = background.b;
                if (grayQuadrant)
                {
                    baseR = 127.0f / 255.0f * 0.25f + baseR * 0.75f;
                    baseG = 127.0f / 255.0f * 0.25f + baseG * 0.75f;
                    baseB = 127.0f / 255.0f * 0.25f + baseB * 0.75f;
                }
                const float r = (rgb.r / 255.0f) * u + baseR * (1.0f - u);
                const float g = (rgb.g / 255.0f) * u + baseG * (1.0f - u);
                const float b = (rgb.b / 255.0f) * u + baseB * (1.0f - u);
                return ColorRgba{static_cast<int>(std::lround(r * 255.0f)), static_cast<int>(std::lround(g * 255.0f)),
                            static_cast<int>(std::lround(b * 255.0f)), 1.0f};
            });
        }
    }

    std::shared_ptr<ColorPickerState> state_;
    ChangeHandler onChanged_;
    std::shared_ptr<msimeui::TextBox> box_;
    bool appliedLight_ = false;
    BoxShadow thumbShadow_;
    BoxShadow activeShadow_;
    QuartzRenderTarget *bitmapTarget_ = nullptr;
    float bitmapDpi_ = 0.0f;
    AppleRef<QuartzBitmap> planeBitmap_;
    float cachedPlaneHue_ = -999.0f;
    bool cachedPlaneLight_ = false;
    AppleRef<QuartzBitmap> hueBitmap_;
    AppleRef<QuartzBitmap> alphaBitmap_;
    int cachedAlphaR_ = -1;
    int cachedAlphaG_ = -1;
    int cachedAlphaB_ = -1;
    bool cachedAlphaLight_ = false;
    float cachedAlphaWidth_ = -1.0f;
    Drag dragging_ = Drag::None;
    int pressedFormat_ = -1;
    int hoveredFormat_ = -1;
    PointF lastPoint_ = {};
    CursorKind cursorKind_ = CursorKind::Arrow;
};

// ---------------------------------------------------------------------------------
// Picker popup: 224×190, right-aligned to the swatch, 6px below it, flips above when
// there is not enough room below (the design's positionPicker()).
// ---------------------------------------------------------------------------------
class ColorPickerPopup final : public msimeui::Popup
{
  public:
    explicit ColorPickerPopup(std::shared_ptr<ColorPickerContent> content)
        : msimeui::Popup(content), content_(content.get())
    {
        SetPadding(10.0f);
        SetCornerRadius(8.0f);
        SetConstrainToViewport(false);
        SetMatchAnchorWidth(false);
    }

    void SetAnchor(const RectF &anchor)
    {
        anchor_ = anchor;
        SetAnchorRect(anchor);
    }

    bool IsUp() const
    {
        return up_;
    }

    void SyncFromState()
    {
        if (content_)
            content_->SyncFromState();
    }

    void LayoutOverlay(const SizeF &viewportSize) override
    {
        constexpr float kWidth = 224.0f;
        constexpr float kHeight = 190.0f;
        constexpr float kGap = 6.0f;
        // positionPicker(): left = rect.right - width, clamped to the window by 8px; below by
        // 6px, flipping above when the space above is larger (or above still fits).
        float left = anchor_.x + anchor_.width - kWidth;
        left = std::max(8.0f, std::min(left, viewportSize.width - kWidth - 8.0f));
        float top = anchor_.y + anchor_.height + kGap;
        bool up = false;
        if (top + kHeight > viewportSize.height - 8.0f)
        {
            const float above = anchor_.y - kGap - kHeight;
            const float spaceAbove = anchor_.y - 8.0f;
            const float spaceBelow = viewportSize.height - 8.0f - (anchor_.y + anchor_.height);
            if (above >= 8.0f || spaceAbove > spaceBelow)
            {
                top = above;
                up = true;
            }
            else
            {
                top = viewportSize.height - 8.0f - kHeight;
            }
        }
        top = std::max(8.0f, top);
        up_ = up;
        SetAppearOrigin(1.0f, up ? 1.0f : 0.0f);
        // MeasureInLayout seeds desiredSize_; without it a Leading-aligned popup arranges
        // with zero height from LayoutOverlay (the base class does the same measure first).
        const SizeF size = MeasureInLayout({std::max(viewportSize.width - 24.0f, kWidth),
                                            std::max(viewportSize.height - 24.0f, kHeight)});
        ArrangeInLayout({std::round(left), std::round(top), kWidth, std::max(size.height, kHeight)});
    }

  protected:
    void RenderChrome(msimeui::DeviceResources &dr) override
    {
        // var(--rs-shadow-overlay) with negative spread, then 1px border inside the box.
        shadow_.Render(dr, bounds_, 8.0f, CurrentPalette().shadowOverlay, 3);
        FillRounded(dr, bounds_, 8.0f, CurrentPalette().bgElevationOverlay);
        StrokeRounded(dr, bounds_, 8.0f, CurrentPalette().borderNeutralFaded, CssBorder());
    }

  private:
    RectF anchor_ = {};
    bool up_ = false;
    ColorPickerContent *content_ = nullptr;
    BoxShadow shadow_;
};

ColorPickerControl::ColorPickerControl(std::wstring resetText) : Row(10.0f), state_(std::make_shared<ColorPickerState>())
{
    InitializeStateFromRgba(*state_, {233, 232, 232, 1.0f});
    swatch_ = std::make_shared<ColorSwatch>();
    reset_ = std::make_shared<Button>(std::move(resetText), ButtonKind::Soft);
    Add(swatch_);
    Add(reset_);
    swatch_->SetColor(Hex(0xE9E8E8));
    swatch_->SetOnClick([this]() { TogglePicker(); });
    reset_->SetOnClick([this]() {
        if (onReset_)
        {
            const auto handler = onReset_;
            handler();
        }
    });
}

ColorPickerControl::~ColorPickerControl()
{
    ClosePicker();
}

void ColorPickerControl::SetOnChange(std::function<void(const std::string &css)> handler)
{
    onChange_ = std::move(handler);
}

void ColorPickerControl::SetOnReset(std::function<void()> handler)
{
    onReset_ = std::move(handler);
}

void ColorPickerControl::SetColor(const QUARTZ_COLOR_F &color, bool automatic)
{
    if (swatch_)
        swatch_->SetColor(color);
    if (reset_)
        reset_->SetActive(automatic);
    const ColorRgba rgba = QuartzToColor(color);
    const std::string css = CssFromColor(rgba);
    if (css == state_->lastCss)
        return;
    const Hsv next = RgbToHsv(rgba.r, rgba.g, rgba.b);
    state_->h = (next.s == 0.0f || next.v == 0.0f) ? state_->h : next.h;
    state_->s = next.s;
    state_->v = next.v;
    state_->alpha = rgba.a;
    state_->draft = Widen(DraftFromHsv({state_->h, state_->s, state_->v}, state_->alpha, state_->format));
    state_->lastCss = css;
    if (popup_)
        popup_->SyncFromState();
    InvalidateVisual();
}

void ColorPickerControl::TogglePicker()
{
    if (popup_)
        ClosePicker();
    else
        OpenPicker();
}

void ColorPickerControl::OpenPicker()
{
    if (popup_ || !swatch_ || !window_)
        return;
    msimeui::Scene *scene = window_->GetScene();
    if (!scene)
        return;
    auto content = std::make_shared<ColorPickerContent>(
        state_, [this](const QUARTZ_COLOR_F &color, const std::string &css) { OnPopupColor(color, css); });
    auto popup = std::make_shared<ColorPickerPopup>(std::move(content));
    popup->SetAnchor(swatch_->GetBounds());
    popup_ = popup;
    swatch_->SetExpanded(true);
    ColorPickerPopup *raw = popup.get();
    scene->AddPopup(popup_, [this, raw]() {
        if (popup_.get() != raw)
            return;
        popup_.reset();
        if (swatch_)
            swatch_->SetExpanded(false);
    });
    scene->RelayoutPopups();
    popup_->BeginAppearAnimation(140.0, popup_->IsUp() ? 2.0f : -2.0f, 0.985f,
                                 msimeui::Easing{0.1f, 0.9f, 0.2f, 1.0f});
    if (window_)
        window_->Invalidate();
}

void ColorPickerControl::ClosePicker()
{
    if (!popup_)
        return;
    auto popup = std::move(popup_);
    if (window_)
    {
        if (msimeui::Scene *scene = window_->GetScene())
            scene->RemovePopup(popup.get(), false);
        window_->Invalidate();
    }
    if (swatch_)
        swatch_->SetExpanded(false);
}

void ColorPickerControl::OnPopupColor(const QUARTZ_COLOR_F &color, const std::string &css)
{
    if (swatch_)
        swatch_->SetColor(color);
    if (onChange_)
    {
        const auto handler = onChange_;
        handler(css);
    }
}
} // namespace native_settings
