#pragma once

// Declarations shared by the control implementation files (Button.cpp, ListView.cpp, ...). Internal to msimeui:
// only src/*.cpp include this, never the public headers or product code.

#include "msimeui/Controls.h"

#include "msimeui/apple/QuartzGraphics.h"
#include "msimeui/apple/CoreTextLayout.h"
#include <string>
#include <vector>
#include "msimeui/apple/AppleRef.h"

namespace msimeui
{
using msimeui::apple::AppleRef;

namespace controls_detail
{
constexpr float kControlCornerRadius = 12.0f;
constexpr float kListItemCornerRadius = 14.0f;

CoreTextFactory *GetSharedCoreTextFactory();
bool PointInRect(const RectF &rect, const PointF &point);
bool PointInRoundedRect(const RectF &rect, float radius, const PointF &point);
SizeF MeasureText(CoreTextFactory *factory, const std::wstring &text, float fontSize, bool bold, float maxWidth);
// Defined once in ControlsInternal.cpp so every control shares the one text-format cache.
AppleRef<CoreTextLayout> CreateCachedTextLayout(CoreTextFactory *factory, const std::wstring &fontFamily,
                                                 const std::wstring &text, float fontSize,
                                                 CORETEXT_FONT_WEIGHT fontWeight, float width, float height,
                                                 CORETEXT_TEXT_ALIGNMENT textAlignment,
                                                 CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment,
                                                 CORETEXT_WORD_WRAPPING wordWrapping,
                                                 const std::vector<std::wstring> &fallbackFamilies = {});
void FillRoundedRect(DeviceResources &deviceResources, const RectF &bounds, float radius, QUARTZ_COLOR_F fill,
                     QUARTZ_COLOR_F stroke, float strokeWidth);
void DrawLabel(DeviceResources &deviceResources, const std::wstring &text, float fontSize, bool bold,
               QUARTZ_COLOR_F color, const RectF &rect, CORETEXT_TEXT_ALIGNMENT alignment,
               CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment,
               CORETEXT_WORD_WRAPPING wrapping = CORETEXT_WORD_WRAPPING_NO_WRAP);
} // namespace controls_detail
} // namespace msimeui
