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
#include "voice-input/voice_input_service.h"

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

namespace
{
// 中/英文是输入法自己的内部状态：只用自绘的光标状态提示（CaretStateIndicator）显示 中/英，
// 不再调用 IMK 的 selectInputMode:，因为系统会据此在光标旁弹出带输入源图标和 TISIconLabels
// 的系统提示（水杉 logo + 水杉）。所有文本客户端共享同一个模式。
bool gSharedImeOpen = true;
bool gSharedImeOpenKnown = false;
} // namespace

@implementation MSInputController
{
    std::unique_ptr<ImkTextClient> _textClient;
    std::unique_ptr<ImkSession> _session;
    BOOL _active;
    BOOL _activating;
}

- (instancetype)initWithServer:(IMKServer *)server delegate:(id)delegate client:(id)inputClient
{
    self = [super initWithServer:server delegate:delegate client:inputClient];
    if (self)
    {
        _textClient = std::make_unique<ImkTextClient>(self, inputClient);
        _session = ImkSession::Create(_textClient.get());
        __weak MSInputController *weakSelf = self;
        _session->SetStatusObserver([weakSelf] { [weakSelf rememberSessionMode]; });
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
    const auto source_tag =
        cgEvent != nullptr ? CGEventGetIntegerValueField(cgEvent, kCGEventSourceUserData) : 0;
    // Voice input posts synthetic text events carrying its own tag: pass them straight to the
    // host so the posted characters never enter the composition engine.
    if (source_tag == VoiceInput::kSyntheticEventTag)
    {
        return NO;
    }
    raw.selfGenerated = source_tag == kMsimeSyntheticEventTag;
    // Voice input gestures (Right Option hold, Ctrl+F9, Space lock, Esc cancel) are observed
    // before the ordinary composition key path.
    const auto flags = raw.modifierFlags;
    bool voice_consumed = false;
    switch (raw.type)
    {
    case RawKeyEvent::Type::FlagsChanged:
        voice_consumed = VoiceInput::HandleFlagsChanged(event.keyCode, flags);
        break;
    case RawKeyEvent::Type::KeyDown:
        voice_consumed = VoiceInput::HandleKeyDown(event.keyCode, flags, event.isARepeat);
        break;
    case RawKeyEvent::Type::KeyUp:
        voice_consumed = VoiceInput::HandleKeyUp(event.keyCode, flags);
        break;
    default:
        break;
    }
    if (voice_consumed)
    {
        return YES;
    }
    return _session->HandleEvent(raw) ? YES : NO;
}

// 会话的中/英文状态变了（Shift、语言栏、配置或外部切换）。同步给之后激活的客户端；
// 同时不触发系统菜单/提示框，光标旁只由 Server 的 CaretStateIndicator 自绘 中/英。
- (void)rememberSessionMode
{
    if (!_active || !_session || _activating)
        return;
    gSharedImeOpen = _session->IsImeOpen();
    gSharedImeOpenKnown = true;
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
    _activating = YES;
    _session->Activate();
    if (!gSharedImeOpenKnown)
    {
        gSharedImeOpen = _session->IsImeOpen();
        gSharedImeOpenKnown = true;
    }
    else if (_session->IsImeOpen() != gSharedImeOpen)
    {
        _session->SetImeOpen(gSharedImeOpen);
    }
    _activating = NO;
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
