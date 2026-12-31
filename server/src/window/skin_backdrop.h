#pragma once

#include "msimeui/DeviceResources.h"

#include <string>

// 皮肤 candidate_window.backdrop 的取值对应哪种系统材质；候选窗与悬浮工具栏共用。
inline msimeui::BackdropMaterial::Source BackdropSourceOf(const std::string &backdrop)
{
    using Source = msimeui::BackdropMaterial::Source;
    if (backdrop == "mica")
        return Source::Wallpaper;
    return backdrop == "liquid_glass" ? Source::LiquidGlass : Source::WindowsBehind;
}
