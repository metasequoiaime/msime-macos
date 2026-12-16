#pragma once

// IMK 菜单（输入法菜单栏图标里的那张菜单）的动作。对应参考实现托盘菜单 TrayMenuPresenter 的各项
// （悬浮工具栏开关、输入方案、表情/符号面板、手写识别板、屏幕键盘、语音输入、设置、关于）。
// 纯 C++ 接口，实现转调 server 的配置与启动函数（menu_actions.cpp）。
#include <string>
#include <vector>

namespace MenuActions
{
struct SchemeChoice
{
    std::string name;  // quanpin / shuangpin / wubi
    std::string label; // UTF-8 显示名
};
const std::vector<SchemeChoice> &SchemeChoices();
std::string CurrentInputScheme();
void SetInputScheme(const std::string &scheme);

bool FloatingToolbarEnabled();
void SetFloatingToolbarEnabled(bool enabled);

void OpenEmojiPanel();
void OpenHandwritingPanel();
void OpenKeyboardPanel();
void ToggleVoiceInput();
void OpenSettings();
void OpenAbout();
} // namespace MenuActions
