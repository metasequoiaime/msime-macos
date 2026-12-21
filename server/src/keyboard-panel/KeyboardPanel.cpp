#include "KeyboardPanel.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"
#include "panels/panel_host_mac.h"

#include <algorithm>
#include <array>
#include <cwctype>

namespace msimeui
{
namespace
{
constexpr float kHeaderHeight = 26.0f;
constexpr float kOuterPadding = 6.0f;
constexpr float kGap = 3.5f;
constexpr size_t kInvalidIndex = static_cast<size_t>(-1);
static_assert(VK_SPACE != 0, "VK_SPACE must not be treated as an invalid virtual key");

bool IsImeCommitKey(WORD virtualKey)
{
    if (virtualKey == VK_SPACE || virtualKey == VK_RETURN || virtualKey == VK_TAB || virtualKey == VK_BACK ||
        virtualKey == VK_DELETE)
    {
        return true;
    }
    return virtualKey >= L'0' && virtualKey <= L'9';
}

bool Contains(const RectF &rect, const PointF &point)
{
    return point.x >= rect.x && point.x <= rect.x + rect.width && point.y >= rect.y && point.y <= rect.y + rect.height;
}

void FillRounded(DeviceResources &resources, const RectF &rect, const QUARTZ_COLOR_F &color, float radius)
{
    auto *target = resources.GetRenderTarget();
    auto *brush = resources.GetSolidColorBrush(color);
    if (target && brush)
    {
        target->FillRoundedRectangle(
            Quartz::RoundedRect(Quartz::RectF(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height), radius, radius),
            brush);
    }
}

void DrawLabel(DeviceResources &resources, const std::wstring &text, const RectF &rect, float size,
               const QUARTZ_COLOR_F &color, CORETEXT_TEXT_ALIGNMENT alignment = CORETEXT_TEXT_ALIGNMENT_CENTER)
{
    auto *target = resources.GetRenderTarget();
    auto *format = resources.GetTextFormat(L"Segoe UI", size, CORETEXT_FONT_WEIGHT_NORMAL, alignment,
                                           CORETEXT_PARAGRAPH_ALIGNMENT_CENTER, CORETEXT_WORD_WRAPPING_NO_WRAP);
    auto *brush = resources.GetSolidColorBrush(color);
    if (target && format && brush)
    {
        target->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format,
                          Quartz::RectF(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height), brush,
                          QUARTZ_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void DrawCloseIcon(DeviceResources &resources, const RectF &rect, const QUARTZ_COLOR_F &color)
{
    auto *target = resources.GetRenderTarget();
    auto *brush = resources.GetSolidColorBrush(color);
    if (!target || !brush)
    {
        return;
    }

    const float centerX = rect.x + rect.width * 0.5f;
    const float centerY = rect.y + rect.height * 0.5f;
    const float shortSide = std::min(rect.width, rect.height);
    const float halfLength = shortSide * 0.22f;
    const float strokeWidth = std::max(shortSide * 0.075f, 1.0f);
    target->DrawLine(Quartz::Point2F(centerX - halfLength, centerY - halfLength),
                     Quartz::Point2F(centerX + halfLength, centerY + halfLength), brush, strokeWidth);
    target->DrawLine(Quartz::Point2F(centerX + halfLength, centerY - halfLength),
                     Quartz::Point2F(centerX - halfLength, centerY + halfLength), brush, strokeWidth);
}

// macOS：参考实现的 IsExtendedVirtualKey / KeyboardEventFlags / PushKeyboardInput 组装 SendInput 的
// INPUT 数组（扩展键标志、扫描码、dwExtraInfo）。CGEvent 不需要这些，按键注入在
// msime::panels::PostKeyStroke 里（panels/panel_host_mac.mm）。

// 没有「辅助功能」权限、发不了按键事件时的退路：能直接对应成文字的键（字母、数字、符号、空格）
// 经输入法的活动客户端上屏；功能键（退格、回车、方向键……）没有对应的文字，什么都不做。
std::wstring KeyText(const std::wstring &normal, const std::wstring &shifted, WORD virtualKey, bool useShift)
{
    if (virtualKey == VK_SPACE)
        return L" ";
    if (normal.size() != 1)
        return {};
    if (std::iswalpha(normal[0]))
        return std::wstring(1, useShift ? static_cast<wchar_t>(std::towupper(normal[0]))
                                        : static_cast<wchar_t>(std::towlower(normal[0])));
    return useShift && !shifted.empty() ? shifted : normal;
}

} // namespace

KeyboardPanel::KeyboardPanel(bool lightTheme) : lightTheme_(lightTheme)
{
    rows_ = {
        {{L"`", L"~", 1.0f, VK_OEM_3},
         {L"1", L"!", 1.0f, L'1'},
         {L"2", L"@", 1.0f, L'2'},
         {L"3", L"#", 1.0f, L'3'},
         {L"4", L"$", 1.0f, L'4'},
         {L"5", L"%", 1.0f, L'5'},
         {L"6", L"^", 1.0f, L'6'},
         {L"7", L"&", 1.0f, L'7'},
         {L"8", L"*", 1.0f, L'8'},
         {L"9", L"(", 1.0f, L'9'},
         {L"0", L")", 1.0f, L'0'},
         {L"-", L"_", 1.0f, VK_OEM_MINUS},
         {L"=", L"+", 1.0f, VK_OEM_PLUS},
         {L"Backspace", L"", 1.9f, VK_BACK}},
        {{L"Tab", L"", 1.5f, VK_TAB},
         {L"q", L"Q", 1.0f, L'Q'},
         {L"w", L"W", 1.0f, L'W'},
         {L"e", L"E", 1.0f, L'E'},
         {L"r", L"R", 1.0f, L'R'},
         {L"t", L"T", 1.0f, L'T'},
         {L"y", L"Y", 1.0f, L'Y'},
         {L"u", L"U", 1.0f, L'U'},
         {L"i", L"I", 1.0f, L'I'},
         {L"o", L"O", 1.0f, L'O'},
         {L"p", L"P", 1.0f, L'P'},
         {L"[", L"{", 1.0f, VK_OEM_4},
         {L"]", L"}", 1.0f, VK_OEM_6},
         {L"\\", L"|", 1.4f, VK_OEM_5}},
        {{L"Caps Lock", L"", 1.85f, VK_CAPITAL, {}, true},
         {L"a", L"A", 1.0f, L'A'},
         {L"s", L"S", 1.0f, L'S'},
         {L"d", L"D", 1.0f, L'D'},
         {L"f", L"F", 1.0f, L'F'},
         {L"g", L"G", 1.0f, L'G'},
         {L"h", L"H", 1.0f, L'H'},
         {L"j", L"J", 1.0f, L'J'},
         {L"k", L"K", 1.0f, L'K'},
         {L"l", L"L", 1.0f, L'L'},
         {L";", L":", 1.0f, VK_OEM_1},
         {L"'", L"\"", 1.0f, VK_OEM_7},
         {L"Enter", L"", 2.0f, VK_RETURN}},
        {{L"Shift", L"", 2.35f, VK_SHIFT, {}, true},
         {L"z", L"Z", 1.0f, L'Z'},
         {L"x", L"X", 1.0f, L'X'},
         {L"c", L"C", 1.0f, L'C'},
         {L"v", L"V", 1.0f, L'V'},
         {L"b", L"B", 1.0f, L'B'},
         {L"n", L"N", 1.0f, L'N'},
         {L"m", L"M", 1.0f, L'M'},
         {L",", L"<", 1.0f, VK_OEM_COMMA},
         {L".", L">", 1.0f, VK_OEM_PERIOD},
         {L"/", L"?", 1.0f, VK_OEM_2},
         {L"Shift", L"", 2.15f, VK_SHIFT, {}, true}},
        {{L"Ctrl", L"", 1.25f, VK_CONTROL, {}, true},
         {L"⌥", L"", 1.25f, VK_MENU, {}, true},
         {L"⌘", L"", 1.25f, VK_LWIN, {}, true},
         {L"空格", L" ", 6.7f, VK_SPACE},
         {L"⌘", L"", 1.25f, VK_LWIN, {}, true},
         {L"⌥", L"", 1.25f, VK_MENU, {}, true},
         {L"Del", L"", 1.25f, VK_DELETE},
         {L"Ctrl", L"", 1.25f, VK_CONTROL, {}, true}},
    };
}

SizeF KeyboardPanel::Measure(const SizeF &availableSize)
{
    return availableSize;
}

void KeyboardPanel::Arrange(const RectF &finalRect)
{
    bounds_ = finalRect;
    closeRect_ = {bounds_.x + bounds_.width - 31.0f, bounds_.y + 2.5f, 26.0f, 20.0f};
    RebuildLayout();
}

void KeyboardPanel::RebuildLayout()
{
    const float contentTop = bounds_.y + kHeaderHeight;
    const float availableHeight = std::max(bounds_.height - kHeaderHeight - kOuterPadding, 1.0f);
    const float rowHeight =
        (availableHeight - kGap * static_cast<float>(rows_.size() - 1)) / static_cast<float>(rows_.size());
    for (size_t rowIndex = 0; rowIndex < rows_.size(); ++rowIndex)
    {
        auto &row = rows_[rowIndex];
        float totalWeight = 0.0f;
        for (const auto &key : row)
            totalWeight += key.weight;
        const float availableWidth = bounds_.width - kOuterPadding * 2.0f - kGap * static_cast<float>(row.size() - 1);
        const float unit = availableWidth / totalWeight;
        float x = bounds_.x + kOuterPadding;
        const float y = contentTop + static_cast<float>(rowIndex) * (rowHeight + kGap);
        for (auto &key : row)
        {
            key.rect = {x, y, unit * key.weight, rowHeight};
            x += key.rect.width + kGap;
        }
    }
}

void KeyboardPanel::Render(DeviceResources &resources)
{
    const QUARTZ_COLOR_F background = Quartz::ColorF(lightTheme_ ? 0xECEEF2 : 0x17181D);
    const QUARTZ_COLOR_F text = Quartz::ColorF(lightTheme_ ? 0x202124 : 0xF1F1F3);
    const QUARTZ_COLOR_F headerText = Quartz::ColorF(lightTheme_ ? 0x555861 : 0xD7D8DD);
    const QUARTZ_COLOR_F keyFill = Quartz::ColorF(lightTheme_ ? 0xFFFFFF : 0x2B2D34);
    const QUARTZ_COLOR_F keyHover = Quartz::ColorF(lightTheme_ ? 0xE1E4EA : 0x41434D);
    const QUARTZ_COLOR_F keyActive = Quartz::ColorF(lightTheme_ ? 0xD7D0E0 : 0x535866);
    const QUARTZ_COLOR_F keyPressed = Quartz::ColorF(lightTheme_ ? 0xC7C9D0 : 0x666A77);
    FillRounded(resources, bounds_, background, 8.0f);
    DrawLabel(resources, L"屏幕键盘", {bounds_.x + 10.0f, bounds_.y, 160.0f, kHeaderHeight}, 11.0f, headerText,
              CORETEXT_TEXT_ALIGNMENT_LEADING);
    if (closeHovered_ || closePressed_)
        FillRounded(resources, closeRect_, keyHover, 4.0f);
    DrawCloseIcon(resources, closeRect_, text);

    size_t flatIndex = 0;
    for (const auto &row : rows_)
    {
        for (const auto &key : row)
        {
            const bool active = IsKeyActive(key);
            const bool hovered = flatIndex == hoveredKey_;
            const bool pressed = flatIndex == pressedKey_;
            const QUARTZ_COLOR_F fill = pressed ? keyPressed : (active ? keyActive : (hovered ? keyHover : keyFill));
            FillRounded(resources, key.rect, fill, 5.0f);
            const bool characterKey = key.normal.size() == 1 && key.normal != L" ";
            const std::wstring label = characterKey && shiftActive_ && !key.shifted.empty() ? key.shifted : key.normal;
            DrawLabel(resources, label, key.rect, characterKey ? 14.0f : 11.0f, text);
            ++flatIndex;
        }
    }
}

bool KeyboardPanel::HitTest(const PointF &point) const
{
    return Contains(bounds_, point);
}

size_t KeyboardPanel::HitKey(const PointF &point) const
{
    size_t index = 0;
    for (const auto &row : rows_)
    {
        for (const auto &key : row)
        {
            if (Contains(key.rect, point))
                return index;
            ++index;
        }
    }
    return kInvalidIndex;
}

bool KeyboardPanel::OnMouseDown(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    RememberInputTargetWindow();
    const PointF dip = window_->ClientPixelsToDips(point);
    closePressed_ = Contains(closeRect_, dip);
    pressedKey_ = closePressed_ ? kInvalidIndex : HitKey(dip);
    InvalidateVisual();
    return true;
}

bool KeyboardPanel::OnMouseUp(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const PointF dip = window_->ClientPixelsToDips(point);
    const bool close = closePressed_ && Contains(closeRect_, dip);
    const size_t hit = HitKey(dip);
    if (pressedKey_ != kInvalidIndex && hit == pressedKey_)
        ActivateKey(hit);
    pressedKey_ = kInvalidIndex;
    closePressed_ = false;
    InvalidateVisual();
    if (close)
        PostMessageW(window_->GetHandle(), WM_CLOSE, 0, 0);
    return true;
}

bool KeyboardPanel::OnMouseMove(const POINT &point, WPARAM)
{
    if (!window_)
        return false;
    const PointF dip = window_->ClientPixelsToDips(point);
    const bool close = Contains(closeRect_, dip);
    const size_t key = close ? kInvalidIndex : HitKey(dip);
    if (closeHovered_ != close || hoveredKey_ != key)
    {
        closeHovered_ = close;
        hoveredKey_ = key;
        InvalidateVisual();
    }
    return true;
}

void KeyboardPanel::OnMouseLeave()
{
    hoveredKey_ = kInvalidIndex;
    closeHovered_ = false;
    InvalidateVisual();
}

bool KeyboardPanel::IsKeyActive(const Key &key) const
{
    if (key.virtualKey == VK_SHIFT)
        return shiftActive_;
    if (key.virtualKey == VK_CAPITAL)
        return capsActive_;
    if (key.virtualKey == VK_CONTROL)
        return ctrlActive_;
    if (key.virtualKey == VK_MENU)
        return altActive_;
    if (key.virtualKey == VK_LWIN)
        return winActive_;
    return false;
}

bool KeyboardPanel::CanSendToForeground() const
{
    if (!window_)
    {
        return false;
    }

    // macOS：面板是输入法进程里的非激活 NSPanel，点击不会改变前台应用；只要前台不是输入法进程自己
    // （例如设置窗口），按键就发得出去。参考实现记录的 inputTargetHwnd_ 在这里用不上。
    return msime::panels::ForegroundIsAnotherApplication();
}

void KeyboardPanel::RememberInputTargetWindow()
{
    // macOS：面板不抢焦点，前台窗口始终是用户的文本框所在应用，不需要记住它（见 CanSendToForeground）。
}

void KeyboardPanel::ActivateKey(size_t target)
{
    if (!CanSendToForeground())
    {
        return;
    }

    size_t index = 0;
    for (auto &row : rows_)
    {
        for (auto &key : row)
        {
            if (index++ != target)
                continue;
            if (key.modifier)
            {
                if (key.virtualKey == VK_SHIFT)
                    shiftActive_ = !shiftActive_;
                else if (key.virtualKey == VK_CAPITAL)
                    capsActive_ = !capsActive_;
                else if (key.virtualKey == VK_CONTROL)
                    ctrlActive_ = !ctrlActive_;
                else if (key.virtualKey == VK_MENU)
                    altActive_ = !altActive_;
                else if (key.virtualKey == VK_LWIN)
                    winActive_ = !winActive_;
            }
            else
            {
                const bool letterKey = key.normal.size() == 1 && std::iswalpha(key.normal[0]);
                const bool shiftedLabel =
                    shiftActive_ && key.normal.size() == 1 && !key.shifted.empty() && key.shifted != key.normal;
                const bool useShift = shiftedLabel || (letterKey && (capsActive_ != shiftActive_));
                const bool includeStickyModifiers = !IsImeCommitKey(key.virtualKey);
                const auto character_for = [&]() -> wchar_t {
                    if (key.virtualKey == VK_SPACE)
                        return L' ';
                    if (key.virtualKey == VK_RETURN)
                        return L'\r';
                    if (key.virtualKey == VK_TAB)
                        return L'\t';
                    if (key.virtualKey == VK_BACK)
                        return 0x7F;
                    if (key.virtualKey == VK_DELETE)
                        return 0;
                    if (key.normal.size() == 1)
                    {
                        if (std::iswalpha(key.normal[0]))
                            return useShift ? static_cast<wchar_t>(std::towupper(key.normal[0]))
                                            : static_cast<wchar_t>(std::towlower(key.normal[0]));
                        return useShift && !key.shifted.empty() ? key.shifted[0] : key.normal[0];
                    }
                    return 0;
                };
                const auto ignoring_for = [&]() -> wchar_t {
                    if (key.virtualKey == VK_SPACE)
                        return L' ';
                    if (key.normal.size() == 1)
                        return std::iswalpha(key.normal[0]) ? static_cast<wchar_t>(std::towlower(key.normal[0]))
                                                            : key.normal[0];
                    return 0;
                };
                const bool delivered = SendKeyStroke(key.virtualKey, useShift && includeStickyModifiers,
                                                     includeStickyModifiers, character_for(), ignoring_for());
                if (!delivered && !(includeStickyModifiers && (ctrlActive_ || altActive_ || winActive_)))
                {
                    // 进程内 IMK 会话和系统事件都不可用时的最后退路：文字键直接上屏。
                    const std::wstring text = KeyText(key.normal, key.shifted, key.virtualKey, useShift);
                    if (!text.empty())
                        msime::panels::CommitTextToActiveClient(text);
                }
                if (shiftActive_)
                    shiftActive_ = false;
            }
            return;
        }
    }
}

bool KeyboardPanel::SendKeyStroke(WORD virtualKey, bool withShift, bool includeStickyModifiers, wchar_t character,
                                  wchar_t characterIgnoringModifiers)
{
    // VK_SPACE is 0x20; compare explicitly to zero instead of using !virtualKey.
    if (virtualKey == 0 || !CanSendToForeground())
    {
        return false;
    }

    // macOS：先走输入法进程内的 IMK 会话（中文输入照常起候选窗，不需要辅助功能权限）；没有活动
    // 会话或键未被处理时退回 CGEventPost。粘滞修饰键按参考实现的顺序包住这次按键；Ctrl 对应
    // Command，Alt 对应 Option，Win 对应 Control。
    msime::panels::KeyStrokeModifiers modifiers;
    modifiers.shift = withShift;
    modifiers.command = includeStickyModifiers && ctrlActive_;
    modifiers.option = includeStickyModifiers && altActive_;
    modifiers.control = includeStickyModifiers && winActive_;
    return msime::panels::PostKeyStroke(virtualKey, modifiers, character, characterIgnoringModifiers);
}

HCURSOR KeyboardPanel::GetCursor() const
{
    return LoadCursor(nullptr, IDC_ARROW);
}
} // namespace msimeui
