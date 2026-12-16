#pragma once

#include <optional>
#include <string>

// 通用剪贴板（NSPasteboard.generalPasteboard）的最小读取接口，给剪贴板历史用。
// 对应参考实现的 GetClipboardSequenceNumber / IsClipboardFormatAvailable(CF_UNICODETEXT) /
// GetClipboardData(CF_UNICODETEXT)。实现在 pasteboard.mm，可在后台线程调用。
namespace msime::mac::pasteboard
{
// 剪贴板内容每变一次就加一（NSPasteboard.changeCount），对应 GetClipboardSequenceNumber。
long ChangeCount();

// 当前内容是否带 http://nspasteboard.org 约定的「隐藏 / 临时 / 自动生成」标记
// （密码管理器复制的密码等）。这类内容不进历史。
bool IsConcealedOrTransient();

// 剪贴板里的纯文本（public.utf8-plain-text / NSPasteboardTypeString）。没有文本时返回 nullopt。
std::optional<std::wstring> ReadString();

// 写入纯文本，清掉原有内容（候选上屏、表情面板等用）。
bool WriteString(const std::wstring &text);
} // namespace msime::mac::pasteboard
