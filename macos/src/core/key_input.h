#pragma once

// 前端的按键输入。macOS 的 NSEvent 在入口处（imk/key_translation）翻译成 Win32 语义：虚拟键码取
// VK_*（数值与 Win32 一致，见 platform/winshim/msime_win_types.h），字符是 ToUnicode 会给出的那个字符
// （已应用 Shift / Caps Lock，没有字符时为 0），修饰键映射：
//   Control → Ctrl，Option → Alt，Command → Win，Shift → Shift。
// 这样参考实现里按 Win32 写的全部按键策略（_IsKeyEaten、热键、分类）原样适用：Ctrl+.、Ctrl+Shift+Space
// 是真正的 Control 键；Command 组合（Cmd+C 等）与 Win 组合一样一律交还宿主。
//
// 参考实现里策略代码随处调用 GetKeyState / GetAsyncKeyState / GetMessageTime 读「当前」键盘状态；
// 这里改成读 KeyboardState::Current()，它在每个按键事件进入前端时更新（IMK 的按键都在主线程上）。

#include <Windows.h>

#include <cstdint>
#include <set>

struct KeyModifiers
{
    bool shift = false;
    bool ctrl = false;
    bool alt = false;
    bool win = false;
    bool capsLock = false;
    // 区分左右（参考实现按扫描码 0x36 / 扩展位区分）。
    bool rightShift = false;
    bool rightCtrl = false;
    bool rightAlt = false;
};

struct KeyInput
{
    enum class Kind
    {
        KeyDown,
        KeyUp,
        // 修饰键本身的按下 / 抬起（macOS 的 NSEventTypeFlagsChanged）。vk 是 VK_SHIFT / VK_CONTROL /
        // VK_MENU / VK_LWIN / VK_CAPITAL，isKeyUp 区分方向。
        ModifierDown,
        ModifierUp,
    };
    Kind kind = Kind::KeyDown;
    UINT vk = 0;
    WCHAR wch = 0;
    KeyModifiers mods;
    bool repeat = false;
    // 修饰键事件：是右侧那一个（右 Shift 等）。
    bool rightSide = false;
    // 毫秒时间戳（GetMessageTime 的替代），只用于同一事件的去重。
    std::uint64_t timeMs = 0;
    // 本输入法自己合成的事件（成对标点的光标移动），参考实现靠 SendInput 的 dwExtraInfo 标记识别。
    bool selfGenerated = false;
    // macOS：参考实现从 lParam 取的 Set 1 扫描码（JIS 假名直输按物理键位取假名）。入口按物理键码（kVK_*）
    // 换成同一位置的扫描码，只覆盖主键区的字符键，其余为 0。
    unsigned scanCode = 0;
};

// 当前键盘状态（GetKeyState / GetAsyncKeyState 的替代）。
class KeyboardState
{
  public:
    static KeyboardState &Current();

    void Update(const KeyInput &input);
    void SetModifiers(const KeyModifiers &mods)
    {
        mods_ = mods;
    }
    const KeyModifiers &Modifiers() const
    {
        return mods_;
    }
    // Win32 语义：按下时最高位为 1，切换键（Caps Lock）亮时最低位为 1。
    SHORT GetKeyState(int vk) const;
    SHORT GetAsyncKeyState(int vk) const
    {
        return GetKeyState(vk);
    }
    std::uint64_t MessageTime() const
    {
        return messageTime_;
    }
    // 除 Shift 以外是否还有别的键按着（参考实现 IsOtherKeyboardKeyDown）。
    bool IsNonShiftKeyDown() const;

  private:
    KeyModifiers mods_;
    std::set<UINT> downKeys_;
    std::uint64_t messageTime_ = 0;
};

// 参考实现 KeyEventSink.cpp 的 CaptureIpcModifiers：0b001 Shift，0b010 Ctrl，0b100 Alt。
inline UINT CaptureIpcModifiers()
{
    const KeyModifiers &m = KeyboardState::Current().Modifiers();
    return (m.shift ? 0b001u : 0u) | (m.ctrl ? 0b010u : 0u) | (m.alt ? 0b100u : 0u);
}

inline bool IsWinKeyDown()
{
    return KeyboardState::Current().Modifiers().win;
}
