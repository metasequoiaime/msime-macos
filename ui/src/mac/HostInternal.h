#pragma once

// msimeui 内部：宿主窗口与编辑器之间的输入法接口（NSTextInputClient 的 C++ 一侧），以及窗口区域。
#include <windows.h>

#include "msimeui/mac/HostWindow.h"

#include <cstddef>
#include <string>
#include <vector>

namespace msimeui::mac
{
// UTF-16 码元范围（NSRange 的语义；location == kNotFound 表示无效）。
struct Range16
{
    static constexpr size_t kNotFound = static_cast<size_t>(-1);
    size_t location = kNotFound;
    size_t length = 0;
};

// 组合串里的一个子句：UTF-16 范围 + 是否为当前（粗下划线）子句。
struct MarkedSegment
{
    size_t start = 0;
    size_t length = 0;
    bool thick = false;
};

// 获得键盘焦点的文本框（TextBox 的编辑器）实现它，宿主视图把 NSTextInputClient 的调用转给它。
// 普通的直接上屏（没有组合串时的 insertText:）不经过这里，而是按 Win32 的 WM_KEYDOWN + WM_CHAR 发给窗口。
class TextInputTarget
{
  public:
    virtual ~TextInputTarget() = default;
    virtual bool HasMarkedText() = 0;
    virtual void SetMarkedText(const std::u16string &text, const std::vector<MarkedSegment> &segments,
                               Range16 selected, Range16 replacement) = 0;
    virtual void UnmarkText() = 0;
    // 有组合串或 replacement 有效时调用：替换并结束组合。
    virtual void InsertText(const std::u16string &text, Range16 replacement) = 0;
    virtual Range16 MarkedRange() = 0;
    virtual Range16 SelectedRange() = 0;
    virtual size_t DocumentLength16() = 0;
    virtual std::u16string Substring(Range16 range, Range16 *actual) = 0;
    // range 起点所在行的矩形，客户区坐标（point）。
    virtual bool FirstRect(Range16 range, RECT *clientRect, Range16 *actual) = 0;
    virtual size_t CharacterIndexForPoint(POINT clientPoint) = 0;
};

// 焦点文本框登记 / 注销自己（对应 TSF 的 ITfThreadMgr::SetFocus(documentMgr)）。
void SetActiveTextInput(HWND hwnd, TextInputTarget *target);
void ClearActiveTextInput(HWND hwnd, TextInputTarget *target);
// 文本或布局变了，输入法需要重新取候选窗位置（invalidateCharacterCoordinates）。
void InvalidateTextInputCoordinates(HWND hwnd);
// 放弃当前组合（discardMarkedText）。
void DiscardMarkedText(HWND hwnd);


// 矩形集合区域（ImageMask 的 CreateAlphaMaskRegion）。
HRGN CreateRegionFromRects(std::vector<RECT> rects);

// 可执行文件所在目录与 bundle 的 Resources 目录（UTF-8 路径；不在 bundle 里时为空）。
std::string ExecutableDirectory();
std::string BundleResourcesDirectory();
} // namespace msimeui::mac
