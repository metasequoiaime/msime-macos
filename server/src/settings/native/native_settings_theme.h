#pragma once

#include "msimeui/apple/QuartzGraphics.h"
#include "msimeui/apple/CoreTextLayout.h"
#include <string>

// Colors and type scale of the Direct2D settings window, taken from the design reference
// ui/docs/settings-design-reference.html (Reshaped "slate" theme with the overrides at the
// end of that file). The `--rs-*` fields are the design's tokens resolved to sRGB; the older
// fields kept their names for the pages that read them and now point at those tokens.
namespace native_settings
{
constexpr QUARTZ_COLOR_F Hex(unsigned rgb, float alpha = 1.0f)
{
    return {static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
            static_cast<float>(rgb & 0xFF) / 255.0f, alpha};
}

constexpr QUARTZ_COLOR_F Rgba(int r, int g, int b, float alpha = 1.0f)
{
    return {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f, alpha};
}

QUARTZ_COLOR_F WithAlpha(QUARTZ_COLOR_F color, float alpha);
// `top` composited over an opaque `bottom`, i.e. what the page shows for a translucent
// color sitting on the window background.
QUARTZ_COLOR_F Over(const QUARTZ_COLOR_F &top, const QUARTZ_COLOR_F &bottom);
// CSS `#rrggbb` / `#rgb` / `#rrggbbaa`; false when the text is not a hex color.
bool ParseCssColor(const std::string &text, QUARTZ_COLOR_F &color);
std::string ToCssHex(const QUARTZ_COLOR_F &color);

// One CSS `box-shadow` layer: offsets, blur and spread in DIPs, then its color.
struct CssShadow
{
    float x;
    float y;
    float blur;
    float spread;
    QUARTZ_COLOR_F color;
};

struct Palette
{
    bool light = false;

    // Design tokens (--rs-color-*).
    QUARTZ_COLOR_F fgNeutral;            // foreground-neutral
    QUARTZ_COLOR_F fgNeutralFaded;       // foreground-neutral-faded
    QUARTZ_COLOR_F fgDisabled;           // foreground-disabled
    QUARTZ_COLOR_F fgPrimary;            // foreground-primary
    QUARTZ_COLOR_F fgCritical;           // foreground-critical
    QUARTZ_COLOR_F fgPositive;           // foreground-positive
    QUARTZ_COLOR_F fgWarning;            // foreground-warning
    QUARTZ_COLOR_F bgPage;               // background-page
    QUARTZ_COLOR_F bgPageFaded;          // background-page-faded, the window
    QUARTZ_COLOR_F bgElevationBase;      // background-elevation-base, cards and fields
    QUARTZ_COLOR_F bgElevationRaised;    // background-elevation-raised
    QUARTZ_COLOR_F bgElevationOverlay;   // background-elevation-overlay, menus and tooltips
    QUARTZ_COLOR_F bgNeutral;            // background-neutral
    QUARTZ_COLOR_F bgNeutralFaded;       // background-neutral-faded
    QUARTZ_COLOR_F bgNeutralHighlighted; // background-neutral-highlighted
    QUARTZ_COLOR_F bgNeutralHighlightedFaded; // background-neutral-highlighted-faded
    QUARTZ_COLOR_F bgDisabled;           // background-disabled
    QUARTZ_COLOR_F bgDisabledFaded;      // background-disabled-faded
    QUARTZ_COLOR_F bgPrimary;            // background-primary
    QUARTZ_COLOR_F bgPrimaryFaded;       // background-primary-faded
    QUARTZ_COLOR_F bgPrimaryHighlighted; // background-primary-highlighted
    QUARTZ_COLOR_F bgCritical;           // background-critical
    QUARTZ_COLOR_F bgCriticalFaded;      // background-critical-faded
    QUARTZ_COLOR_F bgCriticalHighlighted;
    QUARTZ_COLOR_F bgPositive;
    QUARTZ_COLOR_F bgPositiveFaded;
    QUARTZ_COLOR_F bgWarning;
    QUARTZ_COLOR_F bgWarningFaded;
    QUARTZ_COLOR_F borderNeutral;       // border-neutral
    QUARTZ_COLOR_F borderNeutralFaded;  // border-neutral-faded
    QUARTZ_COLOR_F borderDivider;       // border-neutral-faded at 55%, the dividers
    QUARTZ_COLOR_F borderDisabled;      // border-disabled
    QUARTZ_COLOR_F borderPrimary;       // border-primary
    QUARTZ_COLOR_F borderPrimaryFaded;  // border-primary-faded
    QUARTZ_COLOR_F borderCritical;      // border-critical
    QUARTZ_COLOR_F borderCriticalFaded; // border-critical-faded
    QUARTZ_COLOR_F borderPositiveFaded; // border-positive-faded
    QUARTZ_COLOR_F borderWarningFaded;  // border-warning-faded
    QUARTZ_COLOR_F onPrimary;           // on-background-primary

    // --rs-shadow-outline (cards, fields), --rs-shadow-raised (switch thumb),
    // --rs-shadow-overlay (menus, the window).
    CssShadow shadowOutline[2] = {};
    CssShadow shadowRaised[2] = {};
    CssShadow shadowOverlay[3] = {};

    QUARTZ_COLOR_F accent;                // --accent-color
    QUARTZ_COLOR_F accentStrong;          // --accent-strong
    QUARTZ_COLOR_F accentSoft;            // --accent-soft
    QUARTZ_COLOR_F accentSoftBorder;      // --accent-soft-border
    QUARTZ_COLOR_F chromeBg;              // --chrome-bg, the window background
    QUARTZ_COLOR_F sidebarHover;          // --sidebar-hover
    QUARTZ_COLOR_F itemActiveHover;       // --item-active-hover
    QUARTZ_COLOR_F text;                  // --text-color
    QUARTZ_COLOR_F textSecondary;         // --text-secondary
    QUARTZ_COLOR_F textMuted;             // --text-muted
    QUARTZ_COLOR_F textSubtle;            // --text-subtle
    QUARTZ_COLOR_F sidebarItem;           // --sidebar-item-color
    QUARTZ_COLOR_F border;                // --border-color
    QUARTZ_COLOR_F borderStrong;          // --border-strong
    QUARTZ_COLOR_F cardBg;                // --card-bg (translucent in the dark theme)
    QUARTZ_COLOR_F cardBgSolid;           // --card-bg-solid
    QUARTZ_COLOR_F surfaceRaised;         // --surface-raised
    QUARTZ_COLOR_F surfaceSunken;         // --surface-sunken
    QUARTZ_COLOR_F surfaceSubtle;         // --surface-subtle
    QUARTZ_COLOR_F dropdownBg;            // --dropdown-bg
    QUARTZ_COLOR_F dropdownMenuBg;        // --dropdown-menu-bg
    QUARTZ_COLOR_F dropdownMenuBorder;    // --dropdown-menu-border
    QUARTZ_COLOR_F dropdownMenuHighlight; // inset 1px of --dropdown-menu-shadow
    QUARTZ_COLOR_F dropdownItem;          // --dropdown-item-color
    QUARTZ_COLOR_F dropdownItemHover;     // --dropdown-item-hover-bg
    QUARTZ_COLOR_F controlBg;             // --control-bg
    QUARTZ_COLOR_F controlBorder;         // --control-border
    QUARTZ_COLOR_F buttonSecondaryBg;     // --button-secondary-bg
    QUARTZ_COLOR_F buttonSecondaryHover;  // --button-secondary-hover
    QUARTZ_COLOR_F buttonSecondaryText;   // --button-secondary-text
    QUARTZ_COLOR_F kbdBg;                 // --kbd-bg
    QUARTZ_COLOR_F kbdBorder;             // --kbd-border
    QUARTZ_COLOR_F kbdBorderBottom;       // --kbd-border-bottom
    QUARTZ_COLOR_F kbdText;               // --kbd-text
    QUARTZ_COLOR_F kbdShadow;             // --kbd-shadow
    QUARTZ_COLOR_F tableHeaderBg;         // --table-header-bg
    QUARTZ_COLOR_F tableBorder;           // --table-border
    QUARTZ_COLOR_F dangerText;            // --danger-text
    QUARTZ_COLOR_F dangerHover;           // --danger-hover
    QUARTZ_COLOR_F divider;               // --divider-color
    QUARTZ_COLOR_F titlebarBtnHover;      // --titlebar-btn-hover
    QUARTZ_COLOR_F titlebarBtnActive;     // --titlebar-btn-active
    QUARTZ_COLOR_F tooltipBg;             // --tooltip-bg
    QUARTZ_COLOR_F tooltipBorder;         // --tooltip-border
    QUARTZ_COLOR_F tooltipText;           // --tooltip-color
    QUARTZ_COLOR_F toggleOff;             // --toggle-off-bg
    QUARTZ_COLOR_F toggleOn;              // .ftb-toggle-btn.active
    QUARTZ_COLOR_F skinPreviewStageBg;    // --skin-preview-stage-bg
    QUARTZ_COLOR_F overlayBg;             // --overlay-bg
    QUARTZ_COLOR_F toastBg;               // --toast-bg
    QUARTZ_COLOR_F toastBorder;           // --toast-border
    QUARTZ_COLOR_F toastText;             // --toast-text
    QUARTZ_COLOR_F candBg;                // --cand-bg
    QUARTZ_COLOR_F candBorder;            // --cand-border
    QUARTZ_COLOR_F candText;              // --cand-text
    QUARTZ_COLOR_F candNum;               // --cand-num
    QUARTZ_COLOR_F candHover;             // --cand-hover
    QUARTZ_COLOR_F candSelected;          // --cand-selected
    QUARTZ_COLOR_F scrollbarThumb;        // --scrollbar-thumb
    QUARTZ_COLOR_F scrollbarThumbHover;   // --scrollbar-thumb-hover
    QUARTZ_COLOR_F checkboxBorder;        // .check-option input border
    QUARTZ_COLOR_F checkboxBorderHover;   // .check-option input:hover border
    QUARTZ_COLOR_F checkboxChecked;       // .check-option input:checked
    QUARTZ_COLOR_F radioBorder;           // .radio-option input border
    QUARTZ_COLOR_F closeHover;            // .window-button.close:hover
    QUARTZ_COLOR_F closeActive;           // .window-button.close:active

    // --card-shadow as gaussian passes (sigma = blur / 2).
    struct Shadow
    {
        float sigma;
        float alpha;
        float offsetY;
    };
    Shadow cardShadow[2] = {};
    int cardShadowCount = 0;
    Shadow menuShadow[2] = {}; // --dropdown-menu-shadow (outer parts)
};

const Palette &DarkPalette();
const Palette &LightPalette();
const Palette &CurrentPalette();
void SetCurrentPalette(bool light);

// Body text family: the first installed of the design's `font-family` stack
// ("Noto Sans SC", "PingFang SC", "Microsoft YaHei UI", "Microsoft YaHei", "Segoe UI Variable", "Segoe UI").
const std::wstring &UiFontFamily();
// `system-ui`: what form controls (<button>, <input>, <select>) render in unless the page
// sets `font: inherit`; the system message font ("Microsoft YaHei UI" on Chinese Windows).
const std::wstring &SystemFontFamily();
// Windows caption glyphs (Segoe Fluent Icons, or Segoe MDL2 Assets on Windows 10).
const std::wstring &IconFontFamily();
bool IsFontInstalled(const std::wstring &family);

// Device pixels per DIP of the window being laid out. The browser rounds border widths
// to whole device pixels before layout (1px at 150% becomes 1 device pixel), so boxes
// with borders come out slightly smaller than their CSS size; CssBorder reproduces that.
void SetLayoutScale(float scale);
float LayoutScale();
float CssBorder(float cssPixels = 1.0f);

// macOS 上页面按 1:1 点布局：设计稿的 1.1 倍缩放对应 Windows 4K 150% 的窗口尺寸，
// 在 macOS 上以系统字体和系统设置的字号直接排版，不再额外放大。
constexpr float kPageZoom = 1.0f;

// Type scale ([data-rs-theme] overrides of the design reference).
// 字号与 macOS 系统设置保持一致：标题 20 / 正文与侧栏 13 / 次要说明 11（单位 pt）。
constexpr float kFontPageTitle = 20.0f;
constexpr float kFontSectionTitle = 13.0f;
constexpr float kFontBody = 13.0f;
constexpr float kFontCaption = 11.0f;
constexpr float kFontDefault = 13.0f;
constexpr float kLineHeightPageTitle = 24.0f / 20.0f;
constexpr float kLineHeightSectionTitle = 19.0f / 13.0f;
constexpr float kLineHeightBody = 18.0f / 13.0f;
constexpr float kLineHeightCaption = 16.0f / 11.0f;

// 系统字体使用 macOS 的标准字重：Regular / Medium / Semibold。
constexpr CORETEXT_FONT_WEIGHT kWeightRegular = CORETEXT_FONT_WEIGHT_NORMAL;
constexpr CORETEXT_FONT_WEIGHT kWeightMedium = CORETEXT_FONT_WEIGHT_MEDIUM;
constexpr CORETEXT_FONT_WEIGHT kWeightBold = CORETEXT_FONT_WEIGHT_SEMI_BOLD;
constexpr CORETEXT_FONT_WEIGHT kWeightCss500 = CORETEXT_FONT_WEIGHT_MEDIUM;
CORETEXT_FONT_WEIGHT DesignWeight(CORETEXT_FONT_WEIGHT weight);
} // namespace native_settings
