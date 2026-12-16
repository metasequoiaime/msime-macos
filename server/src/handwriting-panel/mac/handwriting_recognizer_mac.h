#pragma once

// 手写识别（macOS）：参考实现用 Windows Ink 的 InkRecognizerContainer（简体中文手写识别器）。
// macOS 没有公开的手写识别 API，这里把笔画按面板上的样子画成白底黑字的图，交给 Vision 的
// VNRecognizeTextRequest（recognitionLanguages 以 zh-Hans 为先）识别，返回候选文字。
// 识别效果不如专用手写识别器：单字、写得工整时最好。

#include "msimeui/Types.h"

#include <string>
#include <vector>

namespace msimeui
{
// strokes 是窗口 DIP 坐标，canvas 是书写区（同一坐标系）。同步执行（单字约几十毫秒）。
// 失败时返回空，并在 error 里写原因。候选按 Vision 的置信度排序：先是整串，再是串里的单字（去重）。
std::vector<std::wstring> RecognizeHandwriting(const std::vector<std::vector<PointF>> &strokes, const RectF &canvas,
                                               std::wstring *error);
} // namespace msimeui
