#pragma once

// 表情面板 / 手写板 / 屏幕键盘在 macOS 上的进程内宿主（docs/PORTING.md「进程模型」）。
//
// 参考实现里这三个面板各是一个独立 exe（wWinMain + 单实例锁 + 自己的消息循环），上屏靠剪贴板或
// SendInput。macOS 上它们是输入法进程里的非激活 NSPanel（msimeui 宿主窗口的 WS_EX_TOOLWINDOW
// 样式），点击不会抢走文本框的焦点；文字经输入法当前活动客户端上屏（worker 帧 InsertText，与语音
// 的 Tsf 模式走同一条路）。
//
// 所有函数只能在主线程调用（settings_launcher 的 Open*/Close*PanelApplication 已经转到主线程）。

#include <windows.h>

#include "msimeui/Theme.h"
#include "panels/panel_key_injector_mac.h"
#include "msimeui/Window.h"

#include <functional>
#include <memory>
#include <string>

namespace msime::panels
{
enum class PanelKind
{
    Emoji,
    Keyboard,
    Handwriting,
};

// 建一个面板窗口（已 Create、已设好 scene，还没显示）。失败返回空。
using PanelFactory = std::function<std::unique_ptr<msimeui::Window>()>;

// 已打开就把它提到最前（不激活），否则用 factory 新建并显示。对应参考实现 main.cpp 的单实例逻辑：
// 第二次启动只是把已有窗口显示出来。
bool OpenPanel(PanelKind kind, const PanelFactory &factory);
// 关闭（对应参考实现 CloseApplication 给面板窗口发 WM_CLOSE）。没开着也算成功。
bool ClosePanel(PanelKind kind);
bool IsPanelOpen(PanelKind kind);
msimeui::Window *PanelWindow(PanelKind kind);

// 面板自己的主题：msimeui::ThemeManager 是进程全局的，而输入法进程里还有候选窗等别的 msimeui
// 窗口。面板的每条窗口消息执行期间临时换上它自己的主题，执行完换回来（创建过程同样处理）。
void InstallPanelTheme(HWND hwnd, const msimeui::Theme &theme);
// 创建窗口期间临时使用 theme 的作用域（WM_NCCREATE / WM_CREATE 在 InstallPanelTheme 之前）。
class ScopedPanelTheme
{
  public:
    explicit ScopedPanelTheme(const msimeui::Theme &theme);
    ~ScopedPanelTheme();
    ScopedPanelTheme(const ScopedPanelTheme &) = delete;
    ScopedPanelTheme &operator=(const ScopedPanelTheme &) = delete;

  private:
    msimeui::Theme saved_;
};

// 面板默认不能成为 key window（WS_EX_NOACTIVATE）。需要键盘的控件（表情面板的搜索框）获得焦点时
// 打开：只有在鼠标按下期间（用户点了它）才真的让面板成为 key window，打开面板时的默认焦点不算。
// 关闭时交还键盘。
void SetPanelKeyboardFocus(HWND hwnd, bool focused);

// 把文字交给输入法当前活动的客户端上屏（worker 帧 InsertText，按线格式容量分段）。没有活动客户端
// （没有任何文本框在用本输入法）时返回 false。
bool CommitTextToActiveClient(const std::wstring &text);
bool HasActiveClient();

// 屏幕键盘的按键注入：参考实现的 SendInput 换成 CGEventPost（经系统事件流到前台应用，输入法照常
// 处理，拼音能组字）。需要「辅助功能」权限；没有权限时第一次调用会请求一次并返回 false。
bool CanPostKeyEvents(bool prompt);
struct KeyStrokeModifiers
{
    bool shift = false;
    bool command = false;
    bool option = false;
    bool control = false;
};
// 一次完整的按键（按下 + 抬起），修饰键先按下、后抬起。virtualKey 是逻辑键值（VK_*），经
// msimeui::mac::MacKeyCodeFromVirtualKey 换成 kVK_*。先交给进程内 IMK 会话；没有活动
// 会话或键未被 IMK 处理时再走 CGEventPost（有辅助功能权限时）。返回 false 表示两条路都
// 没接住，调用方可退回到直接上屏。
bool PostKeyStroke(unsigned virtualKey, const KeyStrokeModifiers &modifiers, wchar_t character = 0,
                   wchar_t characterIgnoringModifiers = 0);
// 前台应用不是输入法进程自己（对应参考实现「前台窗口不是键盘面板本身」的检查）。
bool ForegroundIsAnotherApplication();

// 向 settings_launcher 注册三个面板的打开 / 关闭函数（SetInProcessPanelHandlers）。前端可以显式调用；
// 不调用时 panels 库在载入后自动注册一次（见 panel_host_mac.mm 末尾的 +load）。重复调用无害。
void RegisterInProcessPanels();
} // namespace msime::panels

// 各面板在自己目录的 main.cpp 里实现（参考实现的 wWinMain 改写成进程内的打开 / 关闭）。
bool OpenEmojiPanelInProcess();
bool CloseEmojiPanelInProcess();
bool OpenHandwritingPanelInProcess();
bool CloseHandwritingPanelInProcess();
bool OpenKeyboardPanelInProcess();
bool CloseKeyboardPanelInProcess();
