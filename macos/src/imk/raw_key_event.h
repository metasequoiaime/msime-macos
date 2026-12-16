#pragma once

// IMK handleEvent 收到的 NSEvent 的纯数据形式（imk/input_controller.mm 填写），交给 ImkSession。
// 不含任何 AppKit / Win32 类型，测试可以直接构造。
#include <cstdint>
#include <string>

struct RawKeyEvent
{
    enum class Type
    {
        KeyDown,
        KeyUp,
        FlagsChanged,
    };
    Type type = Type::KeyDown;
    std::uint16_t macKeyCode = 0;    // NSEvent.keyCode（Carbon kVK_*）
    std::uint64_t modifierFlags = 0; // NSEvent.modifierFlags（含 NX_DEVICE* 左右位）
    std::u16string characters;       // NSEvent.characters
    std::u16string charactersIgnoringModifiers;
    bool isRepeat = false;
    double timestamp = 0;       // 秒（NSEvent.timestamp）
    bool selfGenerated = false; // 本输入法合成的事件（CGEvent 的 kCGEventSourceUserData 标记）
};

// NSEventModifierFlags / NX_DEVICE* 位（数值来自 AppKit 与 IOKit 头，这里抄出来免得 C++ 一侧引入它们）。
namespace RawModifierFlag
{
inline constexpr std::uint64_t kCapsLock = 1ull << 16;
inline constexpr std::uint64_t kShift = 1ull << 17;
inline constexpr std::uint64_t kControl = 1ull << 18;
inline constexpr std::uint64_t kOption = 1ull << 19;
inline constexpr std::uint64_t kCommand = 1ull << 20;
inline constexpr std::uint64_t kNumericPad = 1ull << 21;
inline constexpr std::uint64_t kFunction = 1ull << 23;
inline constexpr std::uint64_t kDeviceLeftControl = 0x00000001;
inline constexpr std::uint64_t kDeviceLeftShift = 0x00000002;
inline constexpr std::uint64_t kDeviceRightShift = 0x00000004;
inline constexpr std::uint64_t kDeviceLeftCommand = 0x00000008;
inline constexpr std::uint64_t kDeviceRightCommand = 0x00000010;
inline constexpr std::uint64_t kDeviceLeftOption = 0x00000020;
inline constexpr std::uint64_t kDeviceRightOption = 0x00000040;
inline constexpr std::uint64_t kDeviceRightControl = 0x00002000;
} // namespace RawModifierFlag

// 本输入法合成 CGEvent 时写进 kCGEventSourceUserData 的标记（参考实现 SendInput 的 dwExtraInfo）。
inline constexpr std::int64_t kMsimeSyntheticEventTag = 0x4D535051; // 'MSPQ'
