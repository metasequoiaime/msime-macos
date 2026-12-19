#pragma once

// Layout metrics of the macOS floating toolbar. Keep these in sync with the design reference
// (../msime-design/macos/toolbar/index.html): the settings preview and the real toolbar both
// read these values so they stay pixel-aligned with the design at 100%.
namespace floating_toolbar_metrics
{
// The user-facing "图标尺寸" setting is normalized against this baseline: the default 22 shows
// the toolbar at the design's 100% size.
constexpr float kBaseIconSizeSetting = 22.0f;

constexpr float kBarHeight = 30.0f;
constexpr float kBorderWidth = 1.0f;
constexpr float kPaddingLeft = 7.0f;
constexpr float kPaddingRight = 3.0f;

constexpr float kHandleWidth = 2.0f;
constexpr float kHandleHeight = 12.0f;
constexpr float kHandleRadius = 1.0f;

constexpr float kDividerWidth = 1.0f;
constexpr float kDividerMarginLeft = 8.0f;
constexpr float kDividerMarginRight = 5.0f;

constexpr float kButtonSize = 18.0f;
constexpr float kButtonGap = 5.0f;

constexpr float kIconSize = 16.0f;
} // namespace floating_toolbar_metrics
