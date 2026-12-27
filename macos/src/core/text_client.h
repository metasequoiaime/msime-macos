#pragma once

// 前端对「宿主文档」的全部操作。参考实现里这些是 TSF 的 ITfContext / ITfRange / ITfComposition（在 edit
// session 的 TfEditCookie 下读写）；macOS 上是 IMK 的 IMKTextInput 客户端（imk/imk_text_client.mm），
// 测试里是一个记录调用的假客户端。
//
// 组字模型（docs/porting-log.md「input-pipeline」）：
//   TSF 的组合（ITfComposition）是文档里一段带下划线的真实文本，结束组合 = 文本留在文档里（上屏），
//   取消 = 先把那段文本清空再结束。IMK 的 marked text 语义相同：setMarkedText 显示组合，insertText
//   用最终文本替换 marked text（上屏），setMarkedText:@"" 清掉（取消）。所以 TextService 自己记着
//   组合里的文本，_TerminateComposition 时 InsertText(组合文本) 或 ClearMarkedText。
//
// 坐标：CaretAnchor 返回进程内统一坐标（主屏左上原点、Y 向下、point），point[1] 是光标所在行的底边
// ——与参考实现 Global::Point（_GetTextExt 的 anchor：组合起点所在行的左下角）同一个含义。

#include <cstddef>
#include <string>

class TextClient
{
  public:
    virtual ~TextClient() = default;

    // 把组合显示成 text，光标放在 caret（std::wstring 下标，即码点偏移，0..text.size()；IMK 层换算成
    // UTF-16 的 NSRange）。text 为空等同 ClearMarkedText。
    virtual void SetMarkedText(const std::wstring &text, std::size_t caret) = 0;
    // 日语预编辑：[clauseStart, clauseStart + clauseLength) 是已选定的那段（参考实现的「已转换」显示属性），
    // 其余是待定的假名（「日语待定」属性）。默认不区分，照常显示。
    virtual void SetMarkedTextWithClause(const std::wstring &text, std::size_t caret, std::size_t clauseStart,
                                         std::size_t clauseLength)
    {
        (void)clauseStart;
        (void)clauseLength;
        SetMarkedText(text, caret);
    }
    // 上屏：把 text 写进文档。有 marked text 时替换它（IMK insertText 的语义）。
    virtual void InsertText(const std::wstring &text) = 0;
    // 清掉 marked text，不上屏。
    virtual void ClearMarkedText() = 0;

    // 光标锚点（见文件头）。宿主不给位置时返回 false。
    virtual bool CaretAnchor(int point[2]) = 0;

    // 光标前 / 后最多 count 个字符（码点）（离光标最近的在 back() / front()）。有组合（marked text）时
    // 「光标前」从组合起点往前读（参考实现 _GetPrecedingDocumentChar 以组合范围的起点为锚），「光标后」
    // 从组合终点往后读。宿主不暴露文档内容时返回空串（参考实现：浅文本存储读回 0）。
    virtual std::wstring TextBeforeCaret(std::size_t count) = 0;
    virtual std::wstring TextAfterCaret(std::size_t count) = 0;
    // 中英文间加空格读光标一侧的字符（before 为真读前面，与上面两个函数同一个锚点），区分三种结果：返回 true 且
    // text 非空是读到了；返回 true 且 text 为空是文档在这一侧到头了；返回 false 是宿主不给读。默认实现分不出
    // 「到头」和「不给读」，读不到一律当成不给读。
    virtual bool ReadTextBesideCaret(bool before, std::size_t count, std::wstring &text)
    {
        text = before ? TextBeforeCaret(count) : TextAfterCaret(count);
        return !text.empty();
    }
    // 把光标前 count 个字符换成 replacement，光标留在 replacement 之后。宿主不支持时返回 false。
    virtual bool ReplaceTextBeforeCaret(std::size_t count, const std::wstring &replacement) = 0;
    // 宿主既不暴露文档读回、又需要走删除再补字方案时返回 true（目前仅 kitty 的替换绕行）。
    virtual bool CanRewriteWithoutDocumentReadback()
    {
        return false;
    }
    // 宿主里能不能移动光标。不能时成对标点不补另一半，免得后面的文字落到括号外。
    virtual bool CanMoveCaret()
    {
        return true;
    }
    // 光标左右移动 delta 个字符（成对标点把光标放回两半之间）。宿主不支持时返回 false。
    virtual bool MoveCaret(int delta) = 0;
    // 同上，但必须在返回前就移到位并确认过（紧接着还要往那里写字）；做不到时返回 false，文档不变。
    virtual bool MoveCaretNow(int delta)
    {
        (void)delta;
        return false;
    }

    // 宿主应用的 bundle id（参考实现：宿主进程名），用于 Vim 模式与成对标点的排除名单。
    virtual std::string BundleIdentifier() = 0;
    // 宿主应用的显示名（Vim 模式名单也认应用名）。
    virtual std::string ApplicationName()
    {
        return {};
    }
};
