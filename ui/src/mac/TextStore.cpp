// CTextStore 的 macOS 实现：NSTextInputClient（宿主视图）↔ 编辑器（CTextEditor）。
#include "TextEditor.h"

#include "../DebugLog.h"
#include "HostInternal.h"
#include "string_convert.h"

#include <algorithm>

using msimeui::mac::MarkedSegment;
using msimeui::mac::Range16;

CTextStore::~CTextStore()
{
    if (_focused && _pEditor)
    {
        msimeui::mac::ClearActiveTextInput(_pEditor->GetWnd(), this);
    }
}

std::wstring_view CTextStore::Text() const
{
    const WCHAR *buffer = _pEditor->GetTextBuffer();
    return buffer ? std::wstring_view(buffer, _pEditor->GetTextLength()) : std::wstring_view();
}

size_t CTextStore::ToUtf16(size_t codepoints) const
{
    const std::wstring_view text = Text();
    return msime::text::CodepointOffsetToUtf16(text, std::min(codepoints, text.size()));
}

size_t CTextStore::ToCodepoints(size_t utf16) const
{
    const std::wstring_view text = Text();
    size_t units = 0;
    size_t index = 0;
    while (index < text.size() && units < utf16)
    {
        units += static_cast<uint32_t>(text[index]) > 0xFFFF ? 2 : 1;
        ++index;
    }
    return index;
}

UINT CTextStore::Replace(UINT start, UINT end, const std::wstring &text)
{
    const UINT length = _pEditor->GetTextLength();
    start = std::min(start, length);
    end = std::clamp(end, start, length);
    _pEditor->MoveSelection(start, end);
    _pEditor->InsertAtSelection(text.c_str());
    return start + static_cast<UINT>(text.size());
}

void CTextStore::OnLayoutChange()
{
    if (_focused)
    {
        msimeui::mac::InvalidateTextInputCoordinates(_pEditor->GetWnd());
    }
}

void CTextStore::SetFocus(bool focused)
{
    if (focused == _focused)
    {
        return;
    }
    if (!focused && _composing)
    {
        TerminateComposition();
    }
    _focused = focused;
    if (focused)
    {
        msimeui::mac::SetActiveTextInput(_pEditor->GetWnd(), this);
    }
    else
    {
        msimeui::mac::ClearActiveTextInput(_pEditor->GetWnd(), this);
    }
}

void CTextStore::EndComposition()
{
    if (!_composing)
    {
        return;
    }
    _composing = false;
    _compLength = 0;
    _pEditor->ClearCompositionRenderInfo();
    // 组合期间文本变化不通知（TextBox 的回调判断 IsComposing）；上屏后补一次。
    _pEditor->NotifyTextChanged();
    _pEditor->InvalidateRect();
}

void CTextStore::TerminateComposition()
{
    if (!_composing)
    {
        return;
    }
    // 组合串保留在文本里，输入法那边丢掉它的状态。
    EndComposition();
    msimeui::mac::DiscardMarkedText(_pEditor->GetWnd());
}

void CTextStore::SetMarkedText(const std::u16string &text16, const std::vector<MarkedSegment> &segments,
                               Range16 selected, Range16 replacement)
{
    UINT start = 0;
    UINT end = 0;
    if (_composing)
    {
        start = _compStart;
        end = _compStart + _compLength;
    }
    else if (replacement.location != Range16::kNotFound)
    {
        start = static_cast<UINT>(ToCodepoints(replacement.location));
        end = static_cast<UINT>(ToCodepoints(replacement.location + replacement.length));
    }
    else
    {
        start = std::min(_pEditor->GetSelectionStart(), _pEditor->GetSelectionEnd());
        end = std::max(_pEditor->GetSelectionStart(), _pEditor->GetSelectionEnd());
    }

    const std::wstring text = msime::text::Utf16ToWide(text16);
    if (text.empty())
    {
        _updating = true;
        Replace(start, end, text);
        _updating = false;
        EndComposition();
        OnLayoutChange();
        return;
    }

    _composing = true;
    _updating = true;
    Replace(start, end, text);
    _compStart = start;
    _compLength = static_cast<UINT>(text.size());

    // selectedRange 是组合串内的 UTF-16 范围
    const auto toLocal = [&](size_t utf16) {
        return static_cast<UINT>(msime::text::Utf16OffsetToCodepoint(text16, std::min(utf16, text16.size())));
    };
    UINT caret = _compStart + _compLength;
    UINT caretEnd = caret;
    if (selected.location != Range16::kNotFound)
    {
        caret = _compStart + toLocal(selected.location);
        caretEnd = _compStart + toLocal(selected.location + selected.length);
    }
    _pEditor->MoveSelection(caret, caretEnd);

    // 下划线：细线是普通子句，粗线是当前子句（和 Windows 输入法的显示属性一致）
    _pEditor->ClearCompositionRenderInfo();
    std::vector<MarkedSegment> parts = segments;
    if (parts.empty())
    {
        parts.push_back({0, text16.size(), false});
    }
    for (const MarkedSegment &part : parts)
    {
        TF_DISPLAYATTRIBUTE attribute = {};
        attribute.crText.type = TF_CT_NONE;
        attribute.crBk.type = TF_CT_NONE;
        attribute.crLine.type = TF_CT_NONE;
        attribute.lsStyle = TF_LS_SOLID;
        attribute.fBoldLine = part.thick ? TRUE : FALSE;
        attribute.bAttr = part.thick ? TF_ATTR_TARGET_CONVERTED : TF_ATTR_INPUT;
        const UINT from = _compStart + toLocal(part.start);
        const UINT to = _compStart + toLocal(part.start + part.length);
        if (to > from)
        {
            _pEditor->AddCompositionRenderInfo(static_cast<int>(from), static_cast<int>(to), &attribute);
        }
    }
    _updating = false;
    MSIMEUI_DEBUG_LOG("CTextStore::SetMarkedText start=" << _compStart << " length=" << _compLength);
    _pEditor->InvalidateRect();
    OnLayoutChange();
}

void CTextStore::UnmarkText()
{
    EndComposition();
    OnLayoutChange();
}

void CTextStore::InsertText(const std::u16string &text16, Range16 replacement)
{
    UINT start = 0;
    UINT end = 0;
    if (_composing)
    {
        start = _compStart;
        end = _compStart + _compLength;
    }
    else if (replacement.location != Range16::kNotFound)
    {
        start = static_cast<UINT>(ToCodepoints(replacement.location));
        end = static_cast<UINT>(ToCodepoints(replacement.location + replacement.length));
    }
    else
    {
        start = std::min(_pEditor->GetSelectionStart(), _pEditor->GetSelectionEnd());
        end = std::max(_pEditor->GetSelectionStart(), _pEditor->GetSelectionEnd());
    }
    // 上屏的文字里不该有换行以外的控制字符
    std::wstring text = msime::text::Utf16ToWide(text16);
    text.erase(std::remove_if(text.begin(), text.end(), [](wchar_t ch) { return ch < 0x20 && ch != L'\n'; }),
               text.end());
    _updating = true;
    const bool wasComposing = _composing;
    Replace(start, end, text);
    _updating = false;
    if (wasComposing)
    {
        EndComposition();
    }
    _pEditor->InvalidateRect();
    OnLayoutChange();
}

Range16 CTextStore::MarkedRange()
{
    if (!_composing)
    {
        return {};
    }
    const size_t from = ToUtf16(_compStart);
    return {from, ToUtf16(_compStart + _compLength) - from};
}

Range16 CTextStore::SelectedRange()
{
    const UINT a = std::min(_pEditor->GetSelectionStart(), _pEditor->GetSelectionEnd());
    const UINT b = std::max(_pEditor->GetSelectionStart(), _pEditor->GetSelectionEnd());
    const size_t from = ToUtf16(a);
    return {from, ToUtf16(b) - from};
}

size_t CTextStore::DocumentLength16()
{
    return ToUtf16(Text().size());
}

std::u16string CTextStore::Substring(Range16 range, Range16 *actual)
{
    const size_t total = DocumentLength16();
    if (range.location == Range16::kNotFound || range.location > total)
    {
        if (actual)
            *actual = {};
        return {};
    }
    const size_t from = ToCodepoints(range.location);
    const size_t to = ToCodepoints(std::min(range.location + range.length, total));
    const std::wstring_view text = Text().substr(from, to - from);
    if (actual)
    {
        const size_t start16 = ToUtf16(from);
        *actual = {start16, ToUtf16(to) - start16};
    }
    return msime::text::WideToUtf16(text);
}

bool CTextStore::FirstRect(Range16 range, RECT *clientRect, Range16 *actual)
{
    if (range.location == Range16::kNotFound)
    {
        range = SelectedRange();
    }
    const UINT start = static_cast<UINT>(ToCodepoints(range.location));
    const UINT end = static_cast<UINT>(ToCodepoints(range.location + range.length));
    // 和参考实现 CTextStore::GetTextExt 的算法一致：起止字符的矩形并起来，跨行时取整行。
    RECT rcStart;
    RECT rcEnd;
    const RECT rcHost = _pEditor->GetHostRect();
    RECT result = {};
    if (_pEditor->GetLayout()->RectFromCharPos(start, &rcStart) && _pEditor->GetLayout()->RectFromCharPos(end, &rcEnd))
    {
        rcStart = {rcStart.left + rcHost.left, rcStart.top + rcHost.top, rcStart.right + rcHost.left,
                   rcStart.bottom + rcHost.top};
        rcEnd = {rcEnd.left + rcHost.left, rcEnd.top + rcHost.top, rcEnd.right + rcHost.left,
                 rcEnd.bottom + rcHost.top};
        if (rcStart.top == rcEnd.top)
        {
            result.left = std::min(rcStart.left, rcEnd.left);
            result.right = std::max(rcStart.right, rcEnd.right);
        }
        else
        {
            result.left = rcHost.left + _pEditor->GetLayout()->GetPaddingLeftPixels();
            result.right = std::max(result.left, rcHost.right - _pEditor->GetLayout()->GetPaddingRightPixels());
        }
        result.top = std::min(rcStart.top, rcEnd.top);
        result.bottom = std::max(rcStart.bottom, rcEnd.bottom);
    }
    else
    {
        result = {rcHost.left, rcHost.top, rcHost.left + 1, rcHost.bottom};
    }
    *clientRect = result;
    if (actual)
    {
        *actual = range;
    }
    return true;
}

size_t CTextStore::CharacterIndexForPoint(POINT clientPoint)
{
    const RECT rcHost = _pEditor->GetHostRect();
    const POINT local = {clientPoint.x - rcHost.left, clientPoint.y - rcHost.top};
    const UINT index = _pEditor->GetLayout()->CharPosFromPoint(local);
    if (index == static_cast<UINT>(-1))
    {
        return Range16::kNotFound;
    }
    return ToUtf16(index);
}
