#pragma once

#include <functional>
#include <string>

// macOS：设置窗口是独立 app MetasequoiaImeSettings.app（bundle id
// com.metasequoiaime.MetasequoiaImeSettings，内嵌在输入法 bundle 的 Contents/Applications 下）。
// 已在运行时不再起新进程，而是发分布式通知让它自己处理（参考实现是 PostMessage 给它的窗口）：
//   com.metasequoiaime.MetasequoiaImeSettings.activate  —— kActivateSettings（WM_APP + 1）
//   com.metasequoiaime.MetasequoiaImeSettings.about     —— kOpenSettingsAbout（WM_APP + 2）
//   com.metasequoiaime.MetasequoiaImeSettings.quit      —— kQuitSettings（WM_APP + 5）
// 设置 app 一侧要监听这三个通知（见 docs/porting-log.md）。
//
// 表情面板、手写板、屏幕键盘在 macOS 上是输入法进程内的 NSPanel（docs/PORTING.md），不再是独立
// exe：panels 模块启动时用 SetInProcessPanelHandlers 注册打开 / 关闭函数，下面这些入口转调它们。

bool OpenSettingsApplication();
bool OpenSettingsAboutApplication();
bool CloseSettingsApplication();
bool OpenEmojiPanelApplication();
bool CloseEmojiPanelApplication();
bool OpenKeyboardPanelApplication();
bool CloseKeyboardPanelApplication();
bool OpenHandwritingPanelApplication();
bool CloseHandwritingPanelApplication();

enum class InProcessPanel
{
    Emoji,
    Keyboard,
    Handwriting,
};
// 注册某个面板的打开 / 关闭函数（在主线程上被调用）。传空函数注销。
void SetInProcessPanelHandlers(InProcessPanel panel, std::function<bool()> open, std::function<bool()> close);

// 设置 app 的 bundle id 与三条分布式通知名（设置 app 一侧监听用）。
inline constexpr char kSettingsBundleId[] = "com.metasequoiaime.MetasequoiaImeSettings";
inline constexpr char kSettingsActivateNotification[] = "com.metasequoiaime.MetasequoiaImeSettings.activate";
inline constexpr char kSettingsAboutNotification[] = "com.metasequoiaime.MetasequoiaImeSettings.about";
inline constexpr char kSettingsQuitNotification[] = "com.metasequoiaime.MetasequoiaImeSettings.quit";

// 找设置 app 的位置：METASEQUOIA_IME_SETTINGS_APP 环境变量 → 本 bundle 的
// Contents/Applications、Contents/Helpers、Contents/Resources → 可执行文件旁边（开发构建）→
// LaunchServices 按 bundle id 查。找不到返回空串。
std::string FindSettingsApplicationPath();
