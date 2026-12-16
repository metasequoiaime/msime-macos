#pragma once

#include "msimeui/apple/QuartzGraphics.h"

namespace msimeui
{
struct Brush
{
    QUARTZ_COLOR_F fill = Quartz::ColorF(0xFFFFFF);
    QUARTZ_COLOR_F stroke = Quartz::ColorF(0x000000);
    float strokeWidth = 1.0f;
    float radiusX = 0.0f;
    float radiusY = 0.0f;
};
} // namespace msimeui
