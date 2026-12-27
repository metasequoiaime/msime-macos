#import "imk/imk_text_client.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>

#include <algorithm>

#include "imk/kitty_text_rewrite.h"
#include "imk/raw_key_event.h"
#include "platform/mac/screen_coords.h"
#include "platform/mac/string_convert.h"

namespace
{
NSString *ToNSString(const std::wstring &text)
{
    const std::u16string utf16 = msime::text::WideToUtf16(text);
    return [NSString stringWithCharacters:reinterpret_cast<const unichar *>(utf16.data()) length:utf16.size()];
}

std::wstring ToWide(NSString *text)
{
    if (text.length == 0)
    {
        return {};
    }
    std::u16string utf16(text.length, u'\0');
    [text getCharacters:reinterpret_cast<unichar *>(utf16.data()) range:NSMakeRange(0, text.length)];
    return msime::text::Utf16ToWide(utf16);
}

bool IsValidRange(NSRange range)
{
    return range.location != NSNotFound;
}

NSRange NotFoundRange()
{
    return NSMakeRange(NSNotFound, NSNotFound);
}

// 合成方向键（参考实现 _RunPairedPunctuationCaretMove 的 SendInput），带本输入法的标记，handleEvent
// 收到时放行给宿主。需要「辅助功能」授权里的发送事件权限；没有就返回 false。
bool PostArrowKeys(int delta)
{
    if (delta == 0)
    {
        return true;
    }
    if (@available(macOS 10.15, *))
    {
        if (!CGPreflightPostEventAccess())
        {
            return false;
        }
    }
    const CGKeyCode key = delta < 0 ? kVK_LeftArrow : kVK_RightArrow;
    const int steps = std::min(std::abs(delta), 8);
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStatePrivate);
    for (int i = 0; i < steps; ++i)
    {
        for (const bool down : {true, false})
        {
            CGEventRef event = CGEventCreateKeyboardEvent(source, key, down);
            if (event == nullptr)
            {
                continue;
            }
            CGEventSetFlags(event, kCGEventFlagMaskNumericPad | kCGEventFlagMaskSecondaryFn);
            CGEventSetIntegerValueField(event, kCGEventSourceUserData, kMsimeSyntheticEventTag);
            CGEventPost(kCGSessionEventTap, event);
            CFRelease(event);
        }
    }
    if (source)
    {
        CFRelease(source);
    }
    return true;
}
} // namespace

ImkTextClient::ImkTextClient(IMKInputController *controller, id client) : controller_(controller), client_(client)
{
}

void ImkTextClient::SetSender(id client)
{
    if (client != nil)
    {
        client_ = client;
    }
}

void ImkTextClient::SetMarkedText(const std::wstring &text, std::size_t caret)
{
    if (client_ == nil)
    {
        return;
    }
    if (text.empty())
    {
        ClearMarkedText();
        return;
    }
    NSString *string = ToNSString(text);
    const NSUInteger caret16 = static_cast<NSUInteger>(msime::text::CodepointOffsetToUtf16(text, caret));
    NSDictionary *attributes = nil;
    IMKInputController *controller = controller_;
    if (controller != nil)
    {
        attributes = [controller markForStyle:kTSMHiliteConvertedText atRange:NSMakeRange(0, string.length)];
    }
    if (attributes == nil)
    {
        attributes = @{NSUnderlineStyleAttributeName : @(NSUnderlineStyleSingle)};
    }
    NSAttributedString *marked = [[NSAttributedString alloc] initWithString:string attributes:attributes];
    [client_ setMarkedText:marked
            selectionRange:NSMakeRange(std::min<NSUInteger>(caret16, string.length), 0)
          replacementRange:NotFoundRange()];
}

void ImkTextClient::SetMarkedTextWithClause(const std::wstring &text, std::size_t caret, std::size_t clauseStart,
                                            std::size_t clauseLength)
{
    if (client_ == nil || text.empty() || clauseLength == 0 || clauseStart + clauseLength > text.size())
    {
        SetMarkedText(text, caret);
        return;
    }
    NSString *string = ToNSString(text);
    const NSUInteger caret16 = static_cast<NSUInteger>(msime::text::CodepointOffsetToUtf16(text, caret));
    const NSUInteger start16 = static_cast<NSUInteger>(msime::text::CodepointOffsetToUtf16(text, clauseStart));
    const NSUInteger end16 =
        static_cast<NSUInteger>(msime::text::CodepointOffsetToUtf16(text, clauseStart + clauseLength));
    const NSRange clause = NSMakeRange(start16, end16 - start16);
    NSDictionary *pending = nil;
    NSDictionary *converted = nil;
    IMKInputController *controller = controller_;
    if (controller != nil)
    {
        pending = [controller markForStyle:kTSMHiliteConvertedText atRange:NSMakeRange(0, string.length)];
        converted = [controller markForStyle:kTSMHiliteSelectedConvertedText atRange:clause];
    }
    if (pending == nil)
    {
        pending = @{NSUnderlineStyleAttributeName : @(NSUnderlineStyleSingle)};
    }
    if (converted == nil)
    {
        converted = @{NSUnderlineStyleAttributeName : @(NSUnderlineStyleThick)};
    }
    NSMutableAttributedString *marked = [[NSMutableAttributedString alloc] initWithString:string attributes:pending];
    [marked setAttributes:converted range:clause];
    [client_ setMarkedText:marked
            selectionRange:NSMakeRange(std::min<NSUInteger>(caret16, string.length), 0)
          replacementRange:NotFoundRange()];
}

void ImkTextClient::InsertText(const std::wstring &text)
{
    if (client_ == nil)
    {
        return;
    }
    [client_ insertText:ToNSString(text) replacementRange:NotFoundRange()];
}

void ImkTextClient::ClearMarkedText()
{
    if (client_ == nil)
    {
        return;
    }
    [client_ setMarkedText:@"" selectionRange:NSMakeRange(0, 0) replacementRange:NotFoundRange()];
}

bool ImkTextClient::CaretAnchor(int point[2])
{
    if (client_ == nil)
    {
        return false;
    }
    NSRect rect = NSZeroRect;
    @try
    {
        [client_ attributesForCharacterIndex:0 lineHeightRectangle:&rect];
    }
    @catch (NSException *)
    {
        return false;
    }
    if (rect.origin.x == 0 && rect.origin.y == 0 && rect.size.width == 0 && rect.size.height == 0)
    {
        return false;
    }
    // lineHeightRectangle 是 Cocoa 全局坐标（左下原点）的行矩形；换成进程内统一坐标后取行的底边
    // （参考实现 Global::Point 是组合所在行的左下角）。
    const msime::mac::ScreenRect topLeft =
        msime::mac::FromCocoaRect(rect.origin.x, rect.origin.y, rect.size.width, rect.size.height);
    point[0] = static_cast<int>(topLeft.x);
    point[1] = static_cast<int>(topLeft.y + topLeft.height);
    return true;
}

std::wstring ImkTextClient::TextBeforeCaret(std::size_t count)
{
    if (client_ == nil || count == 0)
    {
        return {};
    }
    const NSRange marked = [client_ markedRange];
    const NSRange selected = [client_ selectedRange];
    const NSUInteger anchor = (IsValidRange(marked) && marked.length > 0) ? marked.location : selected.location;
    if (anchor == NSNotFound || anchor == 0)
    {
        return {};
    }
    const NSUInteger units = std::min<NSUInteger>(anchor, count * 2);
    NSAttributedString *text = nil;
    @try
    {
        text = [client_ attributedSubstringFromRange:NSMakeRange(anchor - units, units)];
    }
    @catch (NSException *)
    {
        return {};
    }
    std::wstring wide = ToWide(text.string);
    if (wide.size() > count)
    {
        wide.erase(0, wide.size() - count);
    }
    return wide;
}

std::wstring ImkTextClient::TextAfterCaret(std::size_t count)
{
    if (client_ == nil || count == 0)
    {
        return {};
    }
    const NSRange marked = [client_ markedRange];
    const NSRange selected = [client_ selectedRange];
    NSUInteger anchor = NSNotFound;
    if (IsValidRange(marked) && marked.length > 0)
        anchor = marked.location + marked.length;
    else if (IsValidRange(selected))
        anchor = selected.location + selected.length;
    if (anchor == NSNotFound)
    {
        return {};
    }
    const NSInteger length = [client_ length];
    if (length <= 0 || static_cast<NSUInteger>(length) <= anchor)
    {
        return {};
    }
    const NSUInteger units = std::min<NSUInteger>(static_cast<NSUInteger>(length) - anchor, count * 2);
    NSAttributedString *text = nil;
    @try
    {
        text = [client_ attributedSubstringFromRange:NSMakeRange(anchor, units)];
    }
    @catch (NSException *)
    {
        return {};
    }
    std::wstring wide = ToWide(text.string);
    if (wide.size() > count)
    {
        wide.resize(count);
    }
    return wide;
}

bool ImkTextClient::ReadTextBesideCaret(bool before, std::size_t count, std::wstring &text)
{
    text.clear();
    if (client_ == nil || count == 0)
    {
        return false;
    }
    const NSRange marked = [client_ markedRange];
    const NSRange selected = [client_ selectedRange];
    const bool hasMarked = IsValidRange(marked) && marked.length > 0;
    if (!hasMarked && !IsValidRange(selected))
    {
        return false;
    }
    // macOS：IMKTextInput 没有 TSF 的「移不动」可看，按文档长度判断到头。长度为 0 的宿主可能只是不暴露文档
    // （与参考实现 CUAS 临时上下文同理），不当成到头。
    const NSInteger length = [client_ length];
    if (length > 0)
    {
        const NSUInteger anchor = before ? (hasMarked ? marked.location : selected.location)
                                         : (hasMarked ? NSMaxRange(marked) : NSMaxRange(selected));
        if ((before && anchor == 0) || (!before && anchor >= static_cast<NSUInteger>(length)))
        {
            return true;
        }
    }
    text = before ? TextBeforeCaret(count) : TextAfterCaret(count);
    return !text.empty();
}

bool ImkTextClient::ReplaceTextBeforeCaret(std::size_t count, const std::wstring &replacement)
{
    if (client_ == nil || count == 0)
    {
        return false;
    }
    const NSRange marked = [client_ markedRange];
    if (IsValidRange(marked) && marked.length > 0)
    {
        return false;
    }
    const NSRange selected = [client_ selectedRange];
    if (!IsValidRange(selected) || selected.length != 0)
    {
        return false;
    }
    const std::wstring before = TextBeforeCaret(count);
    const bool kitty = msime::imk::IsKittyBundleIdentifier(BundleIdentifier());
    if (kitty && count == 1 && replacement.size() == 1)
    {
        const wchar_t replacementChar = replacement[0];
        if (replacementChar < 0x20 || replacementChar == 0x7f || (before.empty() && selected.location == 0))
        {
            return false;
        }
        [client_ insertText:ToNSString(msime::imk::BuildKittyDeleteRewriteText(replacementChar))
            replacementRange:NotFoundRange()];
        return true;
    }
    if (before.size() != count)
    {
        return false;
    }
    const NSUInteger units = static_cast<NSUInteger>(msime::text::WideToUtf16(before).size());
    if (units > selected.location)
    {
        return false;
    }
    [client_ insertText:ToNSString(replacement) replacementRange:NSMakeRange(selected.location - units, units)];
    return true;
}

bool ImkTextClient::CanRewriteWithoutDocumentReadback()
{
    return msime::imk::IsKittyBundleIdentifier(BundleIdentifier());
}

bool ImkTextClient::DeleteForward()
{
    if (client_ == nil)
        return false;
    const NSRange marked = [client_ markedRange];
    if (IsValidRange(marked) && marked.length > 0)
        return false;
    const NSRange selected = [client_ selectedRange];
    if (!IsValidRange(selected) || selected.length != 0)
        return false;
    const std::wstring after = TextAfterCaret(1);
    if (after.empty())
        return true;
    const NSUInteger units = static_cast<NSUInteger>(msime::text::WideToUtf16(after).size());
    [client_ insertText:@"" replacementRange:NSMakeRange(selected.location, units)];
    return true;
}

// IMK 没有设置选区的接口，在目标位置插入空串或空的预编辑都不会移动光标。办法是把目标前面那个字换成内容相同的
// 预编辑再上屏：文档不变，光标留在它后面。目标前面没有字，或者宿主不给读文档时做不到。
bool ImkTextClient::PlanCaretMove(int delta, CaretMove &move)
{
    if (client_ == nil || delta == 0)
    {
        return false;
    }
    const NSRange selected = [client_ selectedRange];
    const NSRange marked = [client_ markedRange];
    if (!IsValidRange(selected) || selected.length != 0 || (IsValidRange(marked) && marked.length > 0))
    {
        return false;
    }
    const std::size_t steps = static_cast<std::size_t>(std::abs(delta));
    const std::wstring around = delta < 0 ? TextBeforeCaret(steps + 1) : TextAfterCaret(steps);
    if (around.size() != (delta < 0 ? steps + 1 : steps))
    {
        return false;
    }
    const auto units = [](const std::wstring &text) {
        return static_cast<NSUInteger>(msime::text::WideToUtf16(text).size());
    };
    move.anchor = ToNSString(std::wstring(1, delta < 0 ? around.front() : around.back()));
    move.target = delta < 0 ? selected.location - units(around.substr(1)) : selected.location + units(around);
    return true;
}

bool ImkTextClient::ApplyCaretMove(id client, const CaretMove &move)
{
    NSString *anchor = move.anchor;
    [client setMarkedText:anchor
           selectionRange:NSMakeRange(anchor.length, 0)
         replacementRange:NSMakeRange(move.target - anchor.length, anchor.length)];
    [client insertText:anchor replacementRange:NotFoundRange()];
    const NSRange after = [client selectedRange];
    return IsValidRange(after) && after.location == move.target;
}

// 系统文本框（NSTextView）立刻执行每一步。Chromium、Firefox 等在处理按键期间会攒着文字、丢掉预编辑的替换范围，
// 移动光标会多写一个字；等按键处理完再移又会和下一个键撞上。前者认得字体属性，后者不认。
bool ImkTextClient::AppliesEditsImmediately()
{
    return [[client_ validAttributesForMarkedText] containsObject:NSFontAttributeName];
}

bool ImkTextClient::CanMoveCaret()
{
    if (client_ == nil)
    {
        return false;
    }
    if (CGPreflightPostEventAccess())
    {
        return true;
    }
    const NSRange selected = [client_ selectedRange];
    return AppliesEditsImmediately() && IsValidRange(selected) &&
           (selected.location == 0 || !TextBeforeCaret(1).empty());
}

bool ImkTextClient::MoveCaret(int delta)
{
    return MoveCaretNow(delta) || (client_ != nil && PostArrowKeys(delta));
}

bool ImkTextClient::MoveCaretNow(int delta)
{
    if (client_ == nil || delta == 0)
    {
        return delta == 0;
    }
    CaretMove move;
    return AppliesEditsImmediately() && PlanCaretMove(delta, move) && ApplyCaretMove(client_, move);
}

std::string ImkTextClient::BundleIdentifier()
{
    if (client_ == nil)
    {
        return {};
    }
    NSString *identifier = [client_ bundleIdentifier];
    return identifier.UTF8String ? identifier.UTF8String : "";
}

std::string ImkTextClient::ApplicationName()
{
    const std::string identifier = BundleIdentifier();
    if (identifier.empty())
    {
        return {};
    }
    NSArray<NSRunningApplication *> *apps =
        [NSRunningApplication runningApplicationsWithBundleIdentifier:@(identifier.c_str())];
    NSString *name = apps.firstObject.localizedName;
    return name.UTF8String ? name.UTF8String : "";
}
