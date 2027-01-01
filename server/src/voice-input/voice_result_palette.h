#pragma once

// 语音结果卡片与它的全文窗口共用的配色。
#include "msimeui/apple/QuartzGraphics.h"

struct VoiceResultPalette
{
    QUARTZ_COLOR_F panel;
    QUARTZ_COLOR_F border;
    QUARTZ_COLOR_F text;
    QUARTZ_COLOR_F secondary;
    QUARTZ_COLOR_F header;
    QUARTZ_COLOR_F hover;
    QUARTZ_COLOR_F accent;
    QUARTZ_COLOR_F primary;
    QUARTZ_COLOR_F primary_hover;
    QUARTZ_COLOR_F on_primary;
};

inline VoiceResultPalette VoiceResultPaletteFor(bool light)
{
    if (light)
    {
        return VoiceResultPalette{
            Quartz::ColorF(1.0f, 1.0f, 1.0f),       Quartz::ColorF(0.0f, 0.0f, 0.0f, 0.09f),
            Quartz::ColorF(0.090f, 0.098f, 0.114f), Quartz::ColorF(0.380f, 0.404f, 0.443f),
            Quartz::ColorF(0.529f, 0.553f, 0.592f), Quartz::ColorF(0.945f, 0.949f, 0.957f),
            Quartz::ColorF(0.184f, 0.416f, 0.345f), Quartz::ColorF(0.106f, 0.114f, 0.129f),
            Quartz::ColorF(0.165f, 0.176f, 0.196f), Quartz::ColorF(1.0f, 1.0f, 1.0f),
        };
    }
    return VoiceResultPalette{
        Quartz::ColorF(0.098f, 0.106f, 0.125f), Quartz::ColorF(1.0f, 1.0f, 1.0f, 0.10f),
        Quartz::ColorF(0.945f, 0.949f, 0.957f), Quartz::ColorF(0.702f, 0.722f, 0.757f),
        Quartz::ColorF(0.529f, 0.557f, 0.600f), Quartz::ColorF(0.180f, 0.192f, 0.220f),
        Quartz::ColorF(0.612f, 0.804f, 0.741f), Quartz::ColorF(0.945f, 0.949f, 0.957f),
        Quartz::ColorF(0.886f, 0.898f, 0.914f), Quartz::ColorF(0.071f, 0.078f, 0.094f),
    };
}
