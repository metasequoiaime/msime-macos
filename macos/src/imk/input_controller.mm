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
    kMenuTagFloatingToolbar = 103,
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

@protocol MSInputModeClient
- (void)selectInputMode:(NSString *)mode;
@end

@implementation MSInputController
{
    std::unique_ptr<ImkTextClient> _textClient;
    std::unique_ptr<ImkSession> _session;
    BOOL _active;
    BOOL _selectingMode;
    BOOL _modeSyncQueued;
    NSString *_reportedMode;
}

- (instancetype)initWithServer:(IMKServer *)server delegate:(id)delegate client:(id)inputClient
{
    self = [super initWithServer:server delegate:delegate client:inputClient];
    if (self)
    {
        _textClient = std::make_unique<ImkTextClient>(self, inputClient);
        _session = ImkSession::Create(_textClient.get());
        __weak MSInputController *weakSelf = self;
        _session->SetStatusObserver([weakSelf] { [weakSelf scheduleModeSync]; });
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

// IMK can report a mode before activation or synchronously during selectInputMode:.
// Defer outbound changes until the current key and its composition callbacks finish.
- (void)scheduleModeSync
{
    if (!_active || _modeSyncQueued || _selectingMode)
        return;
    _modeSyncQueued = YES;
    __weak MSInputController *weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        MSInputController *controller = weakSelf;
        if (!controller)
            return;
        controller->_modeSyncQueued = NO;
        [controller syncInputMode];
    });
}

- (void)syncInputMode
{
    if (!_active || !_session || _selectingMode || !IsOurInputSourceSelected())
        return;
    NSString *mode = [kOurBundleIdentifier stringByAppendingString:_session->IsImeOpen() ? @".Chinese" : @".English"];
    id client = _textClient->Sender();
    if ([_reportedMode isEqualToString:mode] || ![client respondsToSelector:@selector(selectInputMode:)])
        return;
    _selectingMode = YES;
    @try
    {
        [(id<MSInputModeClient>)client selectInputMode:mode];
        _reportedMode = mode;
    }
    @catch (NSException *exception)
    {
        _reportedMode = nil; // The host may have closed while the key was being handled.
    }
    @finally
    {
        _selectingMode = NO;
    }
}

- (void)setValue:(id)value forTag:(long)tag client:(id)sender
{
    if (tag == kTextServiceInputModePropertyTag && !_selectingMode && [value isKindOfClass:NSString.class])
    {
        const BOOL chinese = [value isEqualToString:[kOurBundleIdentifier stringByAppendingString:@".Chinese"]];
        if (chinese || [value isEqualToString:[kOurBundleIdentifier stringByAppendingString:@".English"]])
        {
            _reportedMode = [value copy];
            if (_active && _session && _session->IsImeOpen() != chinese)
                _session->SetImeOpen(chinese);
        }
    }
    [super setValue:value forTag:tag client:sender];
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
    TISInputSourceRef current = TISCopyCurrentKeyboardInputSource();
    if (current)
    {
        NSString *mode = (__bridge NSString *)TISGetInputSourceProperty(current, kTISPropertyInputSourceID);
        if ([mode hasPrefix:[kOurBundleIdentifier stringByAppendingString:@"."]])
            _reportedMode = [mode copy];
        CFRelease(current);
    }
    if (_reportedMode && !_selectingMode)
        _session->SetImeOpen([_reportedMode hasSuffix:@".Chinese"]);
    [self scheduleModeSync];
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

- (NSMenu *)menu
{
    return [MSInputController inputMenuForTarget:self];
}

+ (NSMenu *)inputMenuForTarget:(MSInputController *)target
{
    auto item = [target](NSString *title, NSInteger tag, bool checked = false) {
        NSMenuItem *entry = [[NSMenuItem alloc] initWithTitle:title action:@selector(menuItemSelected:) keyEquivalent:@""];
        entry.tag = tag;
        entry.target = target;
        entry.state = checked ? NSControlStateValueOn : NSControlStateValueOff;
        return entry;
    };
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"水杉"];
    [menu addItem:item(@"悬浮工具栏", kMenuTagFloatingToolbar, MenuActions::FloatingToolbarEnabled())];

    NSMenuItem *schemeItem = [[NSMenuItem alloc] initWithTitle:@"输入方案" action:nil keyEquivalent:@""];
    NSMenu *schemeMenu = [[NSMenu alloc] initWithTitle:@"输入方案"];
    const std::string current = MenuActions::CurrentInputScheme();
    const auto &choices = MenuActions::SchemeChoices();
    for (size_t i = 0; i < choices.size(); ++i)
    {
        [schemeMenu addItem:item(@(choices[i].label.c_str()), kMenuTagSchemeBase + static_cast<NSInteger>(i),
                                 current == choices[i].name)];
    }
    schemeItem.submenu = schemeMenu;
    [menu addItem:schemeItem];
    [menu addItem:item(@"表情/符号面板", kMenuTagEmojiPanel)];
    [menu addItem:item(@"手写识别板", kMenuTagHandwriting)];
    [menu addItem:item(@"屏幕键盘", kMenuTagKeyboardPanel)];
    [menu addItem:item(@"语音输入", kMenuTagVoiceInput)];
    [menu addItem:item(@"设置", kMenuTagSettings)];
    [menu addItem:item(@"关于", kMenuTagAbout)];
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
