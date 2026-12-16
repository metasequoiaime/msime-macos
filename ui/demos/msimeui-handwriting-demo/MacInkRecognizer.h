#pragma once

#include "msimeui/Types.h"

#include <string>
#include <vector>

namespace msimeui
{
// 把笔画（窗口 DIP 坐标）画到白底图上，用 Vision 的文字识别取候选（简体中文、繁体中文、英文）。
// 失败时返回空并在 error 里写原因。
std::vector<std::wstring> RecognizeInkStrokes(const std::vector<std::vector<PointF>> &strokes, const RectF &canvas,
                                              std::wstring *error);
} // namespace msimeui
