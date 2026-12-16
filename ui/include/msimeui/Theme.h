#pragma once

#include "msimeui/apple/QuartzGraphics.h"
#include <string>

namespace msimeui
{
struct Theme
{
    std::wstring uiFontFamily = L"Noto Sans SC";
    std::wstring textInputFontFamily = L"Noto Sans SC";

    QUARTZ_COLOR_F windowBackground = Quartz::ColorF(0xF3F5F8);
    QUARTZ_COLOR_F surface = Quartz::ColorF(0xFFFFFF);
    QUARTZ_COLOR_F surfaceMuted = Quartz::ColorF(0xF8FAFC);
    QUARTZ_COLOR_F border = Quartz::ColorF(0xCBD5E1);
    QUARTZ_COLOR_F borderStrong = Quartz::ColorF(0xD6DCE5);

    QUARTZ_COLOR_F primary = Quartz::ColorF(0x2563EB);
    QUARTZ_COLOR_F primaryPressed = Quartz::ColorF(0x1D4ED8);
    QUARTZ_COLOR_F primarySoft = Quartz::ColorF(0xEFF6FF);
    QUARTZ_COLOR_F primarySoftPressed = Quartz::ColorF(0xDBEAFE);
    QUARTZ_COLOR_F primaryFocus = Quartz::ColorF(0x93C5FD);
    QUARTZ_COLOR_F primaryFocusStrong = Quartz::ColorF(0x60A5FA);

    QUARTZ_COLOR_F success = Quartz::ColorF(0x22C55E);
    QUARTZ_COLOR_F track = Quartz::ColorF(0xE2E8F0);
    QUARTZ_COLOR_F thumb = Quartz::ColorF(0x94A3B8);
    QUARTZ_COLOR_F thumbActive = Quartz::ColorF(0x64748B);

    QUARTZ_COLOR_F textPrimary = Quartz::ColorF(0x0F172A);
    QUARTZ_COLOR_F textSecondary = Quartz::ColorF(0x64748B);
    QUARTZ_COLOR_F textInverse = Quartz::ColorF(0xFFFFFF);
};

class ThemeManager
{
  public:
    static const Theme &GetCurrent();
    static void SetCurrent(Theme theme);
};
} // namespace msimeui
