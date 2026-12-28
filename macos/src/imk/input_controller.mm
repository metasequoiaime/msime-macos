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
#include "imk/ime_mode_memory.h"
#include "imk/ime_session.h"
#include "imk/menu_actions.h"
#include "panels/panel_key_injector_mac.h"
#include "voice-input/voice_input_service.h"

@interface MSInputController (ScreenKeyboard)
- (BOOL)msimeInjectKeyStroke:(const msime::panels::ImeKeyStroke &)stroke;
@end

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

// 中/英文是输入法自己的内部状态：只用自绘的光标状态提示（CaretStateIndicator）显示 中/英，
// 不再调用 IMK 的 selectInputMode:，因为系统会据此在光标旁弹出带输入源图标和 TISIconLabels
// 的系统提示（水杉 logo + 水杉）。记忆范围由 input.ime_mode_scope 决定。
msime::imk::ImeModeMemory &ModeMemory()
{
    static msime::imk::ImeModeMemory memory;
    return memory;
}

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
          for (MSInputController *controller in LiveControllers().allObjects)
          {
              [controller msimeResumeIfServerActive];
          }
          return;
      }
      for (MSInputController *controller in LiveControllers().allObjects)
      {
          [controller msimeTerminalDeactivate];
      }
      // 活跃的控制器可能已经释放（弱表里没有它了），由 server 自己收尾，否则工具栏会留在屏幕上。
      ImkSession::NotifyInputMethodDeselected();
      ModeMemory().Clear();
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
    [NSWorkspace.sharedWorkspace.notificationCenter
        addObserverForName:NSWorkspaceDidTerminateApplicationNotification
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification *note) {
                  NSRunningApplication *app = note.userInfo[NSWorkspaceApplicationKey];
                  if (app.bundleIdentifier != nil)
                      ModeMemory().ForgetApp(app.bundleIdentifier.UTF8String);
                }];
}
} // namespace

namespace
{
// The currently focused IMK controller. The in-process screen keyboard injects
// keys straight into this session so typing Chinese shows candidates without
// requiring Accessibility permission for CGEventPost.
__weak MSInputController *gScreenKeyboardTarget = nil;

unsigned MacKeyCodeForVirtualKey(unsigned vk)
{
    if (vk >= 'A' && vk <= 'Z')
    {
        static constexpr unsigned kLetterKeyCodes[] = {0, 11, 8, 2, 14, 3, 5, 4, 34, 38, 40, 37, 46,
                                                       45, 31, 35, 12, 15, 1, 17, 32, 9, 13, 7, 16, 6};
        return kLetterKeyCodes[vk - 'A'];
    }
    if (vk >= '0' && vk <= '9')
    {
        static constexpr unsigned kDigitKeyCodes[] = {29, 18, 19, 20, 21, 23, 22, 26, 28, 25};
        return kDigitKeyCodes[vk - '0'];
    }
    switch (vk)
    {
    case 0xC0: return 50; // VK_OEM_3 ` ~
    case 0xBD: return 27; // VK_OEM_MINUS - _
    case 0xBB: return 24; // VK_OEM_PLUS = +
    case 0xDB: return 33; // VK_OEM_4 [ {
    case 0xDD: return 30; // VK_OEM_6 ] }
    case 0xDC: return 42; // VK_OEM_5 \ |
    case 0xBA: return 41; // VK_OEM_1 ; :
    case 0xDE: return 39; // VK_OEM_7 ' "
    case 0xBC: return 43; // VK_OEM_COMMA , <
    case 0xBE: return 47; // VK_OEM_PERIOD . >
    case 0xBF: return 44; // VK_OEM_2 / ?
    case 0x20: return 49; // VK_SPACE
    case 0x0D: return 36; // VK_RETURN
    case 0x09: return 48; // VK_TAB
    case 0x08: return 51; // VK_BACK
    case 0x2E: return 117; // VK_DELETE (forward delete)
    case 0x1B: return 53; // VK_ESCAPE
    default: return 0xFFFF;
    }
}

bool InjectScreenKeyboardStroke(const msime::panels::ImeKeyStroke &stroke)
{
    MSInputController *target = gScreenKeyboardTarget;
    if (target == nil)
        return false;
    return [target msimeInjectKeyStroke:stroke] ? true : false;
}
} // namespace

@implementation MSInputController
{
    std::unique_ptr<ImkTextClient> _textClient;
    std::unique_ptr<ImkSession> _session;
    BOOL _active;
    // IMK 视角的激活状态：只由 activateServer: / deactivateServer: 改。切到 ABC 这类键盘布局时系统不发
    // deactivateServer:，切回来也不再发 activateServer:，所以我们自行 TerminalDeactivate 之后要靠它恢复。
    BOOL _serverActive;
    BOOL _activating;
    std::string _modeApp;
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
        static bool injectorInstalled = false;
        if (!injectorInstalled)
        {
            injectorInstalled = true;
            msime::panels::SetImeKeyInjector(&InjectScreenKeyboardStroke);
        }
    }
    return self;
}

- (void)dealloc
{
    if (gScreenKeyboardTarget == self)
        gScreenKeyboardTarget = nil;
    _session.reset();
    _textClient.reset();
}

- (BOOL)msimeInjectKeyStroke:(const msime::panels::ImeKeyStroke &)stroke
{
    if (!_session || !_active || !_textClient)
        return NO;
    const unsigned keyCode = MacKeyCodeForVirtualKey(stroke.virtualKey);
    if (keyCode == 0xFFFF)
        return NO;
    const double timestamp = NSProcessInfo.processInfo.systemUptime;
    const auto send = [&](RawKeyEvent::Type type, unsigned macKeyCode, std::uint64_t flags, wchar_t character,
                          wchar_t ignoring) -> bool {
        RawKeyEvent raw;
        raw.type = type;
        raw.macKeyCode = static_cast<std::uint16_t>(macKeyCode);
        raw.modifierFlags = flags;
        if (type != RawKeyEvent::Type::FlagsChanged)
        {
            if (character != 0)
            {
                raw.characters.assign(1, static_cast<char16_t>(character));
                raw.charactersIgnoringModifiers.assign(1, static_cast<char16_t>(ignoring ? ignoring : character));
            }
        }
        raw.timestamp = timestamp;
        raw.selfGenerated = false;
        return _session->HandleEvent(raw);
    };
    struct ModifierStep
    {
        bool active;
        unsigned macKeyCode;
        std::uint64_t flag;
    };
    const ModifierStep modifiers[] = {
        {stroke.command, kVK_Command, RawModifierFlag::kCommand},
        {stroke.option, kVK_Option, RawModifierFlag::kOption},
        {stroke.control, kVK_Control, RawModifierFlag::kControl},
        {stroke.shift, kVK_Shift, RawModifierFlag::kShift},
    };
    std::uint64_t flags = 0;
    for (const ModifierStep &modifier : modifiers)
    {
        if (!modifier.active)
            continue;
        flags |= modifier.flag;
        (void)send(RawKeyEvent::Type::FlagsChanged, modifier.macKeyCode, flags, 0, 0);
    }
    const bool consumed =
        send(RawKeyEvent::Type::KeyDown, keyCode, flags, stroke.character, stroke.characterIgnoringModifiers);
    (void)send(RawKeyEvent::Type::KeyUp, keyCode, flags, stroke.character, stroke.characterIgnoringModifiers);
    for (auto it = std::rbegin(modifiers); it != std::rend(modifiers); ++it)
    {
        if (!it->active)
            continue;
        flags &= ~it->flag;
        (void)send(RawKeyEvent::Type::FlagsChanged, it->macKeyCode, flags, 0, 0);
    }
    if (consumed)
        return YES;

    // The key was not eaten by the IME (English mode, or a key the host owns).
    // Deliver it through the focused IMK text client so the screen keyboard
    // still works without Accessibility permission. Sticky Command/Option/
    // Control chords stay with the system event path.
    if (stroke.command || stroke.option || stroke.control)
        return NO;
    if (stroke.virtualKey == 0x08) // VK_BACK
    {
        (void)_textClient->ReplaceTextBeforeCaret(1, L"");
        return YES;
    }
    if (stroke.virtualKey == 0x2E) // VK_DELETE
    {
        (void)_textClient->DeleteForward();
        return YES;
    }
    if (stroke.virtualKey == 0x0D) // VK_RETURN
    {
        _textClient->InsertText(L"\n");
        return YES;
    }
    if (stroke.virtualKey == 0x09) // VK_TAB
    {
        _textClient->InsertText(L"\t");
        return YES;
    }
    if (stroke.character != 0 && stroke.character != 0x7F && stroke.character != L'\r' &&
        stroke.character != L'\t')
    {
        _textClient->InsertText(std::wstring(1, stroke.character));
        return YES;
    }
    return NO;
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
    // 输入源通知可能晚于第一个按键；按键能送到这里就说明系统仍把本控制器当作激活的。
    [self msimeResumeIfServerActive];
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

// 会话的中/英文状态变了（Shift、语言栏、配置或外部切换）。记下来供之后激活时恢复；
// 同时不触发系统菜单/提示框，光标旁只由 Server 的 CaretStateIndicator 自绘 中/英。
- (void)rememberSessionMode
{
    if (!_active || !_session || _activating)
        return;
    ModeMemory().Remember(_modeApp, _session->IsImeOpen());
}

- (void)activateServer:(id)sender
{
    [super activateServer:sender];
    if (!_session)
    {
        return;
    }
    _serverActive = YES;
    _textClient->SetSender(sender);
    [self msimeActivateSession];
}

- (void)msimeResumeIfServerActive
{
    if (_session && _serverActive && !_active)
    {
        [self msimeActivateSession];
    }
}

- (void)msimeActivateSession
{
    _active = YES;
    gScreenKeyboardTarget = self;
    _activating = YES;
    _session->Activate();
    _modeApp = _textClient->BundleIdentifier();
    const auto remembered = ModeMemory().Recall(_modeApp, ImkSession::ImeModeScopeIsGlobal());
    if (remembered && _session->IsImeOpen() != *remembered)
        _session->SetImeOpen(*remembered);
    ModeMemory().Remember(_modeApp, _session->IsImeOpen());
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
    _serverActive = NO;
    if (gScreenKeyboardTarget == self)
        gScreenKeyboardTarget = nil;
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
    if (gScreenKeyboardTarget == self)
        gScreenKeyboardTarget = nil;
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
