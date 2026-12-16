// IMK 控制器：每个文本输入客户端一个（参考实现：每个 TSF 线程一个 CMetasequoiaIME）。只做胶水：
// NSEvent → RawKeyEvent → ImkSession（C++ 前端），IMK 生命周期 → Activate / Deactivate，菜单 → MenuActions。
//
// 生命周期映射（docs/porting-log.md「激活生命周期」）：
//   activateServer:     ActivateEx / OnSetFocus —— 连上进程内 server、ClientActivated（新焦点令牌）、状态快照
//   deactivateServer:   OnKillThreadFocus —— 组合上屏、ClientSuspended
//   commitComposition:  宿主要求结束组合（OnCompositionTerminated）
//   输入源被切走        Deactivate —— ClientDeactivated（server 隐藏工具栏）；见 MSInputControllerRegistry
#import <Carbon/Carbon.h>
#import <InputMethodKit/InputMethodKit.h>

#include <memory>

#import "imk/input_controller.h"
#import "imk/imk_text_client.h"
#include "imk/ime_session.h"
#include "imk/menu_actions.h"

namespace
{
enum MenuTag : NSInteger
{
    kMenuTagChineseMode = 100,
    kMenuTagChinesePunctuation,
    kMenuTagFullWidth,
    kMenuTagFloatingToolbar,
    kMenuTagSchemeBase = 200,
    kMenuTagEmojiPanel = 300,
    kMenuTagHandwriting,
    kMenuTagKeyboardPanel,
    kMenuTagVoiceInput,
    kMenuTagSettings,
    kMenuTagAbout,
};

std::u16string ToUtf16(NSString *text)
{
    if (text.length == 0)
    {
        return {};
    }
    std::u16string result(text.length, u'\0');
    [text getCharacters:reinterpret_cast<unichar *>(result.data()) range:NSMakeRange(0, text.length)];
    return result;
}

NSHashTable<MSInputController *> *LiveControllers()
{
    static NSHashTable<MSInputController *> *controllers = [NSHashTable weakObjectsHashTable];
    return controllers;
}

NSString *const kOurBundleIdentifier = @"com.metasequoiaime.inputmethod.MetasequoiaIME";

bool IsOurInputSourceSelected()
{
    TISInputSourceRef source = TISCopyCurrentKeyboardInputSource();
    if (source == nullptr)
    {
        return false;
    }
    CFStringRef bundle = static_cast<CFStringRef>(TISGetInputSourceProperty(source, kTISPropertyBundleID));
    const bool ours = bundle != nullptr && [(__bridge NSString *)bundle isEqualToString:kOurBundleIdentifier];
    CFRelease(source);
    return ours;
}

void SelectedInputSourceChanged(CFNotificationCenterRef, void *, CFStringRef, const void *, CFDictionaryRef)
{
    dispatch_async(dispatch_get_main_queue(), ^{
      if (IsOurInputSourceSelected())
      {
          return;
      }
      for (MSInputController *controller in LiveControllers().allObjects)
      {
          [controller msimeTerminalDeactivate];
      }
    });
}

void EnsureInputSourceObserver()
{
    static bool registered = false;
    if (registered)
    {
        return;
    }
    registered = true;
    CFNotificationCenterAddObserver(CFNotificationCenterGetDistributedCenter(), nullptr, SelectedInputSourceChanged,
                                    kTISNotifySelectedKeyboardInputSourceChanged, nullptr,
                                    CFNotificationSuspensionBehaviorDeliverImmediately);
}
} // namespace

@implementation MSInputController
{
    std::unique_ptr<ImkTextClient> _textClient;
    std::unique_ptr<ImkSession> _session;
    BOOL _active;
}

- (instancetype)initWithServer:(IMKServer *)server delegate:(id)delegate client:(id)inputClient
{
    self = [super initWithServer:server delegate:delegate client:inputClient];
    if (self)
    {
        _textClient = std::make_unique<ImkTextClient>(self, inputClient);
        _session = ImkSession::Create(_textClient.get());
        [LiveControllers() addObject:self];
        EnsureInputSourceObserver();
    }
    return self;
}

- (void)dealloc
{
    _session.reset();
    _textClient.reset();
}

- (NSUInteger)recognizedEvents:(id)sender
{
    (void)sender;
    return NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged;
}

- (BOOL)handleEvent:(NSEvent *)event client:(id)sender
{
    if (event == nil || !_session)
    {
        return NO;
    }
    _textClient->SetSender(sender);
    RawKeyEvent raw;
    switch (event.type)
    {
    case NSEventTypeKeyDown:
        raw.type = RawKeyEvent::Type::KeyDown;
        break;
    case NSEventTypeKeyUp:
        raw.type = RawKeyEvent::Type::KeyUp;
        break;
    case NSEventTypeFlagsChanged:
        raw.type = RawKeyEvent::Type::FlagsChanged;
        break;
    default:
        return NO;
    }
    raw.macKeyCode = event.keyCode;
    raw.modifierFlags = static_cast<std::uint64_t>(event.modifierFlags);
    if (raw.type != RawKeyEvent::Type::FlagsChanged)
    {
        raw.characters = ToUtf16(event.characters);
        raw.charactersIgnoringModifiers = ToUtf16(event.charactersIgnoringModifiers);
        raw.isRepeat = event.isARepeat;
    }
    raw.timestamp = event.timestamp;
    CGEventRef cgEvent = event.CGEvent;
    raw.selfGenerated =
        cgEvent != nullptr && CGEventGetIntegerValueField(cgEvent, kCGEventSourceUserData) == kMsimeSyntheticEventTag;
    return _session->HandleEvent(raw) ? YES : NO;
}

- (void)activateServer:(id)sender
{
    [super activateServer:sender];
    if (!_session)
    {
        return;
    }
    _textClient->SetSender(sender);
    _active = YES;
    _session->Activate();
}

- (void)deactivateServer:(id)sender
{
    if (_session)
    {
        _textClient->SetSender(sender);
        _session->Deactivate();
    }
    _active = NO;
    [super deactivateServer:sender];
}

- (void)commitComposition:(id)sender
{
    if (!_session)
    {
        return;
    }
    _textClient->SetSender(sender);
    _session->CommitComposition();
}

- (void)msimeTerminalDeactivate
{
    if (_session)
    {
        _session->TerminalDeactivate();
    }
    _active = NO;
}

// ---------------------------------------------------------------------------------------------------
// 菜单
// ---------------------------------------------------------------------------------------------------

- (NSMenuItem *)itemWithTitle:(NSString *)title tag:(NSInteger)tag checked:(BOOL)checked
{
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:@selector(menuItemSelected:) keyEquivalent:@""];
    item.tag = tag;
    item.target = self;
    item.state = checked ? NSControlStateValueOn : NSControlStateValueOff;
    return item;
}

- (NSMenu *)menu
{
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"水杉输入法"];
    const bool chinese = _session && _session->IsImeOpen();
    [menu addItem:[self itemWithTitle:@"中文输入" tag:kMenuTagChineseMode checked:chinese]];
    [menu addItem:[self itemWithTitle:@"中文标点"
                                  tag:kMenuTagChinesePunctuation
                              checked:_session && _session->IsPunctuationChinese()]];
    [menu addItem:[self itemWithTitle:@"全角" tag:kMenuTagFullWidth checked:_session && _session->IsFullWidth()]];
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItem:[self itemWithTitle:@"悬浮工具栏"
                                  tag:kMenuTagFloatingToolbar
                              checked:MenuActions::FloatingToolbarEnabled()]];

    NSMenuItem *schemeItem = [[NSMenuItem alloc] initWithTitle:@"输入方案" action:nil keyEquivalent:@""];
    NSMenu *schemeMenu = [[NSMenu alloc] initWithTitle:@"输入方案"];
    const std::string current = MenuActions::CurrentInputScheme();
    const auto &choices = MenuActions::SchemeChoices();
    for (size_t i = 0; i < choices.size(); ++i)
    {
        [schemeMenu addItem:[self itemWithTitle:@(choices[i].label.c_str())
                                            tag:kMenuTagSchemeBase + static_cast<NSInteger>(i)
                                        checked:current == choices[i].name]];
    }
    schemeItem.submenu = schemeMenu;
    [menu addItem:schemeItem];
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItem:[self itemWithTitle:@"表情/符号面板" tag:kMenuTagEmojiPanel checked:NO]];
    [menu addItem:[self itemWithTitle:@"手写识别板" tag:kMenuTagHandwriting checked:NO]];
    [menu addItem:[self itemWithTitle:@"屏幕键盘" tag:kMenuTagKeyboardPanel checked:NO]];
    [menu addItem:[self itemWithTitle:@"语音输入" tag:kMenuTagVoiceInput checked:NO]];
    [menu addItem:[NSMenuItem separatorItem]];
    [menu addItem:[self itemWithTitle:@"设置" tag:kMenuTagSettings checked:NO]];
    [menu addItem:[self itemWithTitle:@"关于" tag:kMenuTagAbout checked:NO]];
    return menu;
}

// IMK 把菜单动作发给控制器，sender 是带 kIMKCommandMenuItemName 的字典。
- (void)menuItemSelected:(id)sender
{
    NSMenuItem *item = nil;
    if ([sender isKindOfClass:[NSDictionary class]])
    {
        item = [(NSDictionary *)sender objectForKey:kIMKCommandMenuItemName];
    }
    else if ([sender isKindOfClass:[NSMenuItem class]])
    {
        item = sender;
    }
    if (item == nil)
    {
        return;
    }
    const NSInteger tag = item.tag;
    switch (tag)
    {
    case kMenuTagChineseMode:
        if (_session)
            _session->SetImeOpen(!_session->IsImeOpen());
        break;
    case kMenuTagChinesePunctuation:
        if (_session)
            _session->TogglePunctuation();
        break;
    case kMenuTagFullWidth:
        if (_session)
            _session->ToggleFullWidth();
        break;
    case kMenuTagFloatingToolbar:
        MenuActions::SetFloatingToolbarEnabled(!MenuActions::FloatingToolbarEnabled());
        break;
    case kMenuTagEmojiPanel:
        MenuActions::OpenEmojiPanel();
        break;
    case kMenuTagHandwriting:
        MenuActions::OpenHandwritingPanel();
        break;
    case kMenuTagKeyboardPanel:
        MenuActions::OpenKeyboardPanel();
        break;
    case kMenuTagVoiceInput:
        MenuActions::ToggleVoiceInput();
        break;
    case kMenuTagSettings:
        MenuActions::OpenSettings();
        break;
    case kMenuTagAbout:
        MenuActions::OpenAbout();
        break;
    default:
        if (tag >= kMenuTagSchemeBase && tag < kMenuTagSchemeBase + 50)
        {
            const auto &choices = MenuActions::SchemeChoices();
            const size_t index = static_cast<size_t>(tag - kMenuTagSchemeBase);
            if (index < choices.size())
                MenuActions::SetInputScheme(choices[index].name);
        }
        break;
    }
}

@end
