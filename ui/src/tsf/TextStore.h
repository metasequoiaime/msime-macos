#pragma once

// macOS 版的文本存储：参考实现这里是 TSF 的 ITextStoreACP；macOS 上输入法通过宿主视图的
// NSTextInputClient 访问文本框，这个类实现它的 C++ 一侧（msimeui::mac::TextInputTarget）。编辑器调用的
// 通知接口（OnSelectionChange / OnTextChange / OnLayoutChange / GetCurrentCompositionView / OnMouseEvent）
// 保持原名，编辑器代码不用改。
//
// 组合串直接写进编辑器的文本里（和 TSF 一样），用 COMPOSITIONRENDERINFO 画下划线；文本位置在这里换算：
// 编辑器按码点（wchar_t），NSTextInputClient 按 UTF-16 码元。
#include "../mac/HostInternal.h"

#include "msctf.h"

class CTextEditor;

class CTextStore final : public msimeui::mac::TextInputTarget
{
  public:
    explicit CTextStore(CTextEditor *pEditor) : _pEditor(pEditor)
    {
    }
    ~CTextStore() override;

    ULONG AddRef()
    {
        return ++_cRef;
    }
    ULONG Release()
    {
        const ULONG remaining = --_cRef;
        if (remaining == 0)
        {
            delete this;
        }
        return remaining;
    }

    // ---- 编辑器的通知 ----------------------------------------------------------------------
    void OnSelectionChange()
    {
    }
    void OnTextChange(LONG, LONG, LONG)
    {
        if (!_updating)
        {
            OnLayoutChange();
        }
    }
    void OnLayoutChange();
    // 非空表示有组合串（参考实现返回 ITfCompositionView*，调用方只判断真假）。
    const void *GetCurrentCompositionView() const
    {
        return _composing ? this : nullptr;
    }
    void OnMouseEvent(UINT, UINT, DWORD, BOOL *pbEaten)
    {
        // TSF 的鼠标接收器（输入法接管组合串上的点击）在 macOS 上没有对应物。
        if (pbEaten)
        {
            *pbEaten = FALSE;
        }
    }

    // 对应 ITfThreadMgr::SetFocus(documentMgr) / SetFocus(nullptr)
    void SetFocus(bool focused);
    // 结束组合：组合串按当前内容留在文本里（ITfContextOwnerCompositionServices::TerminateComposition）。
    void TerminateComposition();

    // ---- msimeui::mac::TextInputTarget -----------------------------------------------------
    bool HasMarkedText() override
    {
        return _composing;
    }
    void SetMarkedText(const std::u16string &text, const std::vector<msimeui::mac::MarkedSegment> &segments,
                       msimeui::mac::Range16 selected, msimeui::mac::Range16 replacement) override;
    void UnmarkText() override;
    void InsertText(const std::u16string &text, msimeui::mac::Range16 replacement) override;
    msimeui::mac::Range16 MarkedRange() override;
    msimeui::mac::Range16 SelectedRange() override;
    size_t DocumentLength16() override;
    std::u16string Substring(msimeui::mac::Range16 range, msimeui::mac::Range16 *actual) override;
    bool FirstRect(msimeui::mac::Range16 range, RECT *clientRect, msimeui::mac::Range16 *actual) override;
    size_t CharacterIndexForPoint(POINT clientPoint) override;

  private:
    std::wstring_view Text() const;
    size_t ToUtf16(size_t codepoints) const;
    size_t ToCodepoints(size_t utf16) const;
    // 替换 [start, end)（码点）为 text，返回插入后的末尾。
    UINT Replace(UINT start, UINT end, const std::wstring &text);
    void EndComposition();

    CTextEditor *_pEditor;
    ULONG _cRef = 1;
    bool _focused = false;
    bool _composing = false;
    bool _updating = false;
    UINT _compStart = 0;
    UINT _compLength = 0;
};
