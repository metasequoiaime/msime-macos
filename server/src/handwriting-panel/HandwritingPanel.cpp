#include "HandwritingPanel.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Fonts.h"
#include "msimeui/Window.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>

#include "handwriting-panel/mac/handwriting_recognizer_mac.h"
#include "msimeui/mac/HostWindow.h"
#include "panels/panel_host_mac.h"

namespace msimeui
{
namespace
{
constexpr size_t kInvalid = static_cast<size_t>(-1);

bool Contains(const RectF &r, const PointF &p)
{
    return p.x >= r.x && p.x <= r.x + r.width && p.y >= r.y && p.y <= r.y + r.height;
}

QUARTZ_RECT_F D2DRect(const RectF &r)
{
    return Quartz::RectF(r.x, r.y, r.x + r.width, r.y + r.height);
}

void Fill(DeviceResources &resources, const RectF &rect, QUARTZ_COLOR_F color, float radius = 0.0f)
{
    auto *target = resources.GetRenderTarget();
    auto *brush = resources.GetSolidColorBrush(color);
    if (!target || !brush)
        return;
    if (radius > 0.0f)
        target->FillRoundedRectangle(Quartz::RoundedRect(D2DRect(rect), radius, radius), brush);
    else
        target->FillRectangle(D2DRect(rect), brush);
}

void Outline(DeviceResources &resources, const RectF &rect, QUARTZ_COLOR_F color, float width = 1.0f, float radius = 0.0f)
{
    auto *target = resources.GetRenderTarget();
    auto *brush = resources.GetSolidColorBrush(color);
    if (!target || !brush)
        return;
    if (radius > 0.0f)
        target->DrawRoundedRectangle(Quartz::RoundedRect(D2DRect(rect), radius, radius), brush, width);
    else
        target->DrawRectangle(D2DRect(rect), brush, width);
}

void Text(DeviceResources &resources, const std::wstring &text, const RectF &rect, float size, QUARTZ_COLOR_F color,
          CORETEXT_TEXT_ALIGNMENT alignment = CORETEXT_TEXT_ALIGNMENT_CENTER,
          CORETEXT_FONT_WEIGHT weight = CORETEXT_FONT_WEIGHT_NORMAL)
{
    auto *target = resources.GetRenderTarget();
    auto *format = resources.GetTextFormat(L"Noto Sans SC", size, weight, alignment, CORETEXT_PARAGRAPH_ALIGNMENT_CENTER,
                                           CORETEXT_WORD_WRAPPING_NO_WRAP);
    auto *brush = resources.GetSolidColorBrush(color);
    if (target && format && brush)
        target->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format, D2DRect(rect), brush,
                          QUARTZ_DRAW_TEXT_OPTIONS_CLIP);
}

void DrawCloseIcon(DeviceResources &resources, const RectF &rect, QUARTZ_COLOR_F color)
{
    auto *target = resources.GetRenderTarget();
    auto *brush = resources.GetSolidColorBrush(color);
    if (!target || !brush)
        return;
    const float cx = rect.x + rect.width * 0.5f;
    const float cy = rect.y + rect.height * 0.5f;
    const float half = std::min(rect.width, rect.height) * 0.19f;
    target->DrawLine({cx - half, cy - half}, {cx + half, cy + half}, brush, 1.5f);
    target->DrawLine({cx + half, cy - half}, {cx - half, cy + half}, brush, 1.5f);
}

// 按钮图标取自图标字体：Windows 11 用 Segoe Fluent Icons，Windows 10 回退 Segoe MDL2 Assets。
// 不能把 ↶ 之类的符号直接写进文字，Noto Sans SC 没有这些字形，会画成缺字方框。
// 两种字体都没有该字形时只画文字标签，和悬浮工具栏的降级方式一致。
void IconButtonContent(DeviceResources &resources, const RectF &rect, wchar_t iconCodepoint, const std::wstring &label,
                       QUARTZ_COLOR_F color)
{
    const IconGlyph icon = ResolveIconGlyph(iconCodepoint);
    if (!icon.family)
    {
        Text(resources, label, rect, 13.5f, color);
        return;
    }

    const float fontSize = 13.5f;
    const float iconSize = 13.0f;
    const float gap = 7.0f;
    // 标签只有两个汉字，宽度按字号估算即可。
    const float labelWidth = fontSize * static_cast<float>(label.size()) + 2.0f;
    const float left = rect.x + (rect.width - (iconSize + gap + labelWidth)) * 0.5f;
    auto *target = resources.GetRenderTarget();
    // 图标字体只有一种字重，请求 SemiBold 由 DirectWrite 模拟加粗，线条和旁边的文字更协调。
    auto *format =
        resources.GetTextFormat(icon.family, iconSize, CORETEXT_FONT_WEIGHT_SEMI_BOLD, CORETEXT_TEXT_ALIGNMENT_CENTER,
                                CORETEXT_PARAGRAPH_ALIGNMENT_CENTER, CORETEXT_WORD_WRAPPING_NO_WRAP);
    auto *brush = resources.GetSolidColorBrush(color);
    if (target && format && brush)
        target->DrawTextW(&icon.codepoint, 1, format, D2DRect({left, rect.y, iconSize, rect.height}), brush);
    Text(resources, label, {left + iconSize + gap, rect.y, labelWidth, rect.height}, fontSize, color,
         CORETEXT_TEXT_ALIGNMENT_LEADING);
}

void DrawInkStroke(DeviceResources &resources, const std::vector<PointF> &points, QuartzBrush *brush)
{
    auto *target = resources.GetRenderTarget();
    if (!target || !brush || points.size() < 2)
        return;

    msimeui::apple::AppleRef<QuartzFactory> factory;
    target->GetFactory(&factory);
    msimeui::apple::AppleRef<QuartzPathGeometry> geometry;
    msimeui::apple::AppleRef<QuartzGeometrySink> sink;
    if (!factory || FAILED(factory->CreatePathGeometry(&geometry)) || FAILED(geometry->Open(&sink)))
        return;

    sink->BeginFigure({points.front().x, points.front().y}, QUARTZ_FIGURE_BEGIN_FILLED);
    for (size_t i = 1; i < points.size(); ++i)
        sink->AddLine({points[i].x, points[i].y});
    sink->EndFigure(QUARTZ_FIGURE_END_OPEN);
    if (FAILED(sink->Close()))
        return;

    QUARTZ_STROKE_STYLE_PROPERTIES properties = {};
    properties.startCap = QUARTZ_CAP_STYLE_ROUND;
    properties.endCap = QUARTZ_CAP_STYLE_ROUND;
    properties.dashCap = QUARTZ_CAP_STYLE_ROUND;
    properties.lineJoin = QUARTZ_LINE_JOIN_ROUND;
    properties.miterLimit = 10.0f;
    properties.dashStyle = QUARTZ_DASH_STYLE_SOLID;
    msimeui::apple::AppleRef<QuartzStrokeStyle> strokeStyle;
    if (FAILED(factory->CreateStrokeStyle(properties, nullptr, 0, &strokeStyle)))
        return;
    target->DrawGeometry(geometry.Get(), brush, 4.0f, strokeStyle.Get());
}

void AddUniqueCandidate(std::vector<std::wstring> &candidates, const std::wstring &value)
{
    std::wstring text = value;
    if (!text.empty() && candidates.size() < 12 &&
        std::find(candidates.begin(), candidates.end(), text) == candidates.end())
        candidates.push_back(std::move(text));
}

bool ContainsCjk(const std::wstring &text)
{
    return std::any_of(text.begin(), text.end(), [](wchar_t ch) {
        return (ch >= 0x3400 && ch <= 0x4DBF) || (ch >= 0x4E00 && ch <= 0x9FFF) || (ch >= 0xF900 && ch <= 0xFAFF);
    });
}
} // namespace

SizeF HandwritingPanel::Measure(const SizeF &availableSize)
{
    return availableSize;
}

void HandwritingPanel::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    RebuildLayout();
}

void HandwritingPanel::RebuildLayout()
{
    const float pad = 20.0f;
    headerRect_ = {bounds_.x, bounds_.y, bounds_.width, 34.0f};
    closeRect_ = {bounds_.x + bounds_.width - 28.0f, bounds_.y + 6.0f, 22.0f, 22.0f};
    const float top = bounds_.y + 50.0f;
    const float contentWidth = std::max(1.0f, bounds_.width - pad * 2.0f);
    const float leftWidth = contentWidth * 0.42f;
    canvasRect_ = {bounds_.x + pad, top, leftWidth, leftWidth};
    const float bottom = canvasRect_.y + canvasRect_.height;
    resultsRect_ = {canvasRect_.x + canvasRect_.width + 24.0f, top, std::max(1.0f, contentWidth - leftWidth - 24.0f),
                    std::max(1.0f, bounds_.y + bounds_.height - pad - top)};
    undoRect_ = {canvasRect_.x, bottom + 14.0f, 100.0f, 36.0f};
    clearRect_ = {undoRect_.x + undoRect_.width + 10.0f, undoRect_.y, 100.0f, 36.0f};
    candidateRects_.clear();
    const float gap = 8.0f;
    const float cellWidth = (resultsRect_.width - gap * 3.0f) / 4.0f;
    const float gridTop = resultsRect_.y + 36.0f;
    for (size_t i = 0; i < 12; ++i)
        candidateRects_.push_back({resultsRect_.x + static_cast<float>(i % 4) * (cellWidth + gap),
                                   gridTop + static_cast<float>(i / 4) * (cellWidth + gap), cellWidth, cellWidth});
}

void HandwritingPanel::Render(DeviceResources &resources)
{
    const QUARTZ_COLOR_F background = Quartz::ColorF(lightTheme_ ? 0xF7F7FA : 0x202027);
    const QUARTZ_COLOR_F canvas = Quartz::ColorF(lightTheme_ ? 0xFFFFFF : 0x25262D);
    const QUARTZ_COLOR_F surface = Quartz::ColorF(lightTheme_ ? 0xFFFFFF : 0x292A31);
    const QUARTZ_COLOR_F surfaceHover = Quartz::ColorF(lightTheme_ ? 0xF0E8F2 : 0x3B3240);
    const QUARTZ_COLOR_F border = Quartz::ColorF(lightTheme_ ? 0xC8C8D0 : 0x45454F);
    const QUARTZ_COLOR_F accent = Quartz::ColorF(lightTheme_ ? 0x7A3E91 : 0xD88BDE);
    const QUARTZ_COLOR_F text = Quartz::ColorF(lightTheme_ ? 0x202027 : 0xF5F5F7);
    const QUARTZ_COLOR_F mutedText = Quartz::ColorF(lightTheme_ ? 0x686873 : 0xB8B8C0);
    Fill(resources, bounds_, background);
    Fill(resources, headerRect_, background);
    Text(resources, L"\u6c34\u6749\u624b\u5199\u8bc6\u522b\u677f",
         {headerRect_.x + 14.0f, headerRect_.y, 220.0f, headerRect_.height}, 13.0f, text, CORETEXT_TEXT_ALIGNMENT_LEADING,
         CORETEXT_FONT_WEIGHT_NORMAL);
    if (closeHovered_ || closePressed_)
        Fill(resources, closeRect_, closePressed_ ? surfaceHover : surface, 5.0f);
    DrawCloseIcon(resources, closeRect_, text);

    Fill(resources, canvasRect_, canvas, 8.0f);
    Outline(resources, canvasRect_, border, 1.0f, 8.0f);
    auto *target = resources.GetRenderTarget();
    auto *inkBrush = resources.GetSolidColorBrush(text);
    if (target && inkBrush)
    {
        for (const auto &stroke : strokes_)
            DrawInkStroke(resources, stroke, inkBrush);
    }
    if (strokes_.empty())
        Text(resources, L"\u8bf7\u5728\u8fd9\u91cc\u4e66\u5199", canvasRect_, 16.0f, mutedText);

    Text(resources, L"\u8bc6\u522b\u7ed3\u679c", {resultsRect_.x, resultsRect_.y, resultsRect_.width, 26.0f}, 16.0f,
         text, CORETEXT_TEXT_ALIGNMENT_LEADING, CORETEXT_FONT_WEIGHT_SEMI_BOLD);
    for (size_t i = 0; i < candidateRects_.size(); ++i)
    {
        const bool hovered = i == hoveredCandidate_;
        Fill(resources, candidateRects_[i], hovered ? surfaceHover : surface, 6.0f);
        Outline(resources, candidateRects_[i], hovered ? accent : border, hovered ? 2.0f : 1.0f, 5.0f);
        if (i < candidates_.size())
        {
            // The window is sized in physical pixels while Direct2D lays out in DIPs. Keep glyphs
            // proportional to the actual cell so high-DPI displays cannot clip the candidates.
            const float lengthScale = candidates_[i].size() > 1 ? static_cast<float>(candidates_[i].size()) : 1.0f;
            const float fontSize = std::clamp(
                std::min(candidateRects_[i].height * 0.52f, (candidateRects_[i].width - 10.0f) / lengthScale), 12.0f,
                28.0f);
            const RectF textRect = {candidateRects_[i].x + 3.0f, candidateRects_[i].y + 2.0f,
                                    candidateRects_[i].width - 6.0f, candidateRects_[i].height - 4.0f};
            Text(resources, candidates_[i], textRect, fontSize, text);
        }
    }
    Text(resources, hint_, {resultsRect_.x, resultsRect_.y + resultsRect_.height - 30.0f, resultsRect_.width, 24.0f},
         12.0f, mutedText, CORETEXT_TEXT_ALIGNMENT_LEADING);

    Fill(resources, undoRect_, surface, 6.0f);
    Fill(resources, clearRect_, surface, 6.0f);
    Outline(resources, undoRect_, border, 1.0f, 6.0f);
    Outline(resources, clearRect_, border, 1.0f, 6.0f);
    IconButtonContent(resources, undoRect_, 0xE7A7, L"\u64a4\u9500", text);
    IconButtonContent(resources, clearRect_, 0xE711, L"\u91cd\u5199", text);
}

bool HandwritingPanel::HitTest(const PointF &point) const
{
    return Contains(bounds_, point);
}

size_t HandwritingPanel::HitCandidate(const PointF &point) const
{
    for (size_t i = 0; i < candidateRects_.size() && i < candidates_.size(); ++i)
        if (Contains(candidateRects_[i], point))
            return i;
    return kInvalid;
}

bool HandwritingPanel::OnMouseDown(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const PointF p = window_->ClientPixelsToDips(point);
    closePressed_ = Contains(closeRect_, p);
    if (closePressed_)
    {
        InvalidateVisual();
        return true;
    }
    pressedCandidate_ = HitCandidate(p);
    if (Contains(canvasRect_, p))
    {
        drawing_ = true;
        strokes_.push_back({p});
    }
    InvalidateVisual();
    return true;
}

bool HandwritingPanel::OnMouseMove(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const PointF p = window_->ClientPixelsToDips(point);
    const bool closeHover = Contains(closeRect_, p);
    const size_t hover = HitCandidate(p);
    if (hover != hoveredCandidate_ || closeHover != closeHovered_)
    {
        hoveredCandidate_ = hover;
        closeHovered_ = closeHover;
        InvalidateVisual();
    }
    if (drawing_ && !strokes_.empty())
    {
        PointF clipped = {std::clamp(p.x, canvasRect_.x, canvasRect_.x + canvasRect_.width),
                          std::clamp(p.y, canvasRect_.y, canvasRect_.y + canvasRect_.height)};
        const PointF last = strokes_.back().back();
        if (std::abs(clipped.x - last.x) + std::abs(clipped.y - last.y) >= 0.5f)
        {
            strokes_.back().push_back(clipped);
            InvalidateVisual();
        }
    }
    return true;
}

bool HandwritingPanel::OnMouseUp(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const PointF p = window_->ClientPixelsToDips(point);
    const bool close = closePressed_ && Contains(closeRect_, p);
    closePressed_ = false;
    if (close)
    {
        PostMessageW(window_->GetHandle(), WM_CLOSE, 0, 0);
    }
    else if (drawing_)
    {
        drawing_ = false;
        if (strokes_.back().size() < 2)
            strokes_.pop_back();
        Recognize();
    }
    else if (pressedCandidate_ != kInvalid && pressedCandidate_ == HitCandidate(p))
        CopyCandidate(pressedCandidate_);
    else if (Contains(undoRect_, p))
    {
        if (!strokes_.empty())
            strokes_.pop_back();
        Recognize();
    }
    else if (Contains(clearRect_, p))
        Clear();
    pressedCandidate_ = kInvalid;
    InvalidateVisual();
    return true;
}

void HandwritingPanel::OnMouseLeave()
{
    hoveredCandidate_ = kInvalid;
    closeHovered_ = false;
    InvalidateVisual();
}

void HandwritingPanel::Recognize()
{
    candidates_.clear();
    if (strokes_.empty())
    {
        hint_ = L"\u5728\u5de6\u4fa7\u4e66\u5199\uff0c\u677e\u5f00\u9f20\u6807\u540e\u81ea\u52a8\u8bc6\u522b";
        return;
    }
    // macOS：Windows Ink 的 InkRecognizerContainer 换成 Vision 文字识别（handwriting_recognizer_mac.h）。
    // 候选排序保持参考实现：含汉字的在前，其余在后，最多 12 个。
    std::wstring error;
    std::vector<std::wstring> chineseCandidates;
    std::vector<std::wstring> otherCandidates;
    for (const std::wstring &value : RecognizeHandwriting(strokes_, canvasRect_, &error))
    {
        if (ContainsCjk(value))
            AddUniqueCandidate(chineseCandidates, value);
        else
            AddUniqueCandidate(otherCandidates, value);
    }
    for (const auto &candidate : chineseCandidates)
        AddUniqueCandidate(candidates_, candidate);
    for (const auto &candidate : otherCandidates)
        AddUniqueCandidate(candidates_, candidate);

    if (!error.empty())
        hint_ = L"\u8bc6\u522b\u5931\u8d25\uff1a" + error;
    else
        hint_ = candidates_.empty() ? L"\u672a\u8bc6\u522b\u5230\u5185\u5bb9\uff0c\u8bf7\u5199\u5f97\u5927\u4e00\u4e9b\u3001\u5de5\u6574\u4e00\u4e9b"
                                    : (msime::panels::HasActiveClient() ? L"\u70b9\u51fb\u5019\u9009\u7ed3\u679c\u5373\u53ef\u4e0a\u5c4f"
                                                                          : L"\u70b9\u51fb\u5019\u9009\u7ed3\u679c\u5373\u53ef\u590d\u5236");
}

void HandwritingPanel::CopyCandidate(size_t index)
{
    // macOS：面板在输入法进程里，候选直接经活动客户端上屏（参考实现的独立进程只能放进剪贴板）。
    // 没有文本框在用本输入法时退回参考实现的行为：复制到剪贴板。
    if (index >= candidates_.size() || !window_)
        return;
    if (msime::panels::CommitTextToActiveClient(candidates_[index]))
    {
        hint_ = L"\u5df2\u4e0a\u5c4f\uff1a" + candidates_[index];
        strokes_.clear();
        candidates_.clear();
        return;
    }
    if (!msimeui::mac::CopyTextToPasteboard(candidates_[index]))
        return;
    hint_ = L"\u5df2\u590d\u5236\uff1a" + candidates_[index];
}

void HandwritingPanel::Clear()
{
    strokes_.clear();
    candidates_.clear();
    hint_ = L"\u5df2\u6e05\u7a7a\uff0c\u8bf7\u91cd\u65b0\u4e66\u5199";
}

HCURSOR HandwritingPanel::GetCursor() const
{
    return LoadCursor(nullptr, drawing_ ? IDC_CROSS : IDC_HAND);
}
} // namespace msimeui
