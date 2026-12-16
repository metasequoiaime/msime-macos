#pragma once

#include "msimeui/apple/QuartzGraphics.h"
#include <string>

// Colors and type scale of the Direct2D settings window. Every value was taken from a CSS
// custom property of the former web settings page (styles/variables.css, see
// native_settings_pages.h); the property name is noted where it is not obvious.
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

struct Palette
{
    bool light = false;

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

// Body text family: the first installed of the page's `font-family` stack
// ("Noto Sans SC", "Microsoft YaHei", "Segoe UI Variable", "Segoe UI").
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

// Type scale (variables.css :root).
constexpr float kFontPageTitle = 18.0f;
constexpr float kFontSectionTitle = 15.0f;
constexpr float kFontBody = 14.0f;
constexpr float kFontCaption = 12.0f;
// `body` sets no font-size, so anything that inherits it renders at 16px.
constexpr float kFontDefault = 16.0f;
constexpr float kLineHeightCaption = 1.6f;
} // namespace native_settings
