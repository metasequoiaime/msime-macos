#include "imk/menu_actions.h"

#include "config/ime_config.h"
#include "ipc/event_listener.h"
#include "settings/settings_launcher.h"
#include "voice-input/voice_input_service.h"

namespace MenuActions
{
const std::vector<SchemeChoice> &SchemeChoices()
{
    static const std::vector<SchemeChoice> choices = [] {
        std::vector<SchemeChoice> items = {{"quanpin", "全拼"}, {"shuangpin", "双拼"}, {"wubi", "五笔"}};
        if (IsZhuyinDictionaryAvailable())
            items.push_back({"zhuyin", "注音（大千）"});
        return items;
    }();
    return choices;
}

std::string CurrentInputScheme()
{
    return GetConfiguredInputSchemeName();
}

// 参考实现托盘菜单：SetConfiguredInputScheme 成功后 ApplyConfiguredInputScheme（UI 线程上重建会话并广播）。
// 进程内走同一条 Aux 通知（InputSchemeChanged → WM_APPLY_IME_INPUT_SCHEME）。
void SetInputScheme(const std::string &scheme)
{
    if (scheme != GetConfiguredInputSchemeName() && SetConfiguredInputScheme(scheme))
    {
        FanyNamedPipe::HandleAuxMessage(L"InputSchemeChanged");
    }
}

bool FloatingToolbarEnabled()
{
    return GetConfiguredFloatingToolbarEnabled();
}

void SetFloatingToolbarEnabled(bool enabled)
{
    if (SetConfiguredFloatingToolbarEnabled(enabled))
    {
        // ApplyConfiguredFloatingToolbarVisibility 属于 window 模块；配置重读时一并生效。
        FanyNamedPipe::HandleAuxMessage(L"ConfigChanged");
    }
}

void OpenEmojiPanel()
{
    OpenEmojiPanelApplication();
}

void OpenHandwritingPanel()
{
    OpenHandwritingPanelApplication();
}

void OpenKeyboardPanel()
{
    OpenKeyboardPanelApplication();
}

void ToggleVoiceInput()
{
    VoiceInput::ToggleRecording();
}

void OpenSettings()
{
    OpenSettingsApplication();
}

void OpenAbout()
{
    OpenSettingsAboutApplication();
}
} // namespace MenuActions
