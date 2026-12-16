#pragma once

// 前端的逻辑键值（docs/PORTING.md「命名：全仓 Mac 风格」）：数值与参考实现按 Win32 虚拟键写的
// 按键策略一致（它们就是那套逻辑键值），名字用 kKey*。macOS 的物理键码（Carbon kVK_*）只在
// key_translation.cpp 的入口表里出现。
#include <cstdint>

namespace KeyCode
{
inline constexpr std::uint32_t kKeyBack = 0x08;
inline constexpr std::uint32_t kKeyTab = 0x09;
inline constexpr std::uint32_t kKeyClear = 0x0C;
inline constexpr std::uint32_t kKeyReturn = 0x0D;
inline constexpr std::uint32_t kKeyShift = 0x10;
inline constexpr std::uint32_t kKeyControl = 0x11;
inline constexpr std::uint32_t kKeyMenu = 0x12; // Option
inline constexpr std::uint32_t kKeyCapital = 0x14;
inline constexpr std::uint32_t kKeyEscape = 0x1B;
inline constexpr std::uint32_t kKeySpace = 0x20;
inline constexpr std::uint32_t kKeyPrior = 0x21;
inline constexpr std::uint32_t kKeyNext = 0x22;
inline constexpr std::uint32_t kKeyEnd = 0x23;
inline constexpr std::uint32_t kKeyHome = 0x24;
inline constexpr std::uint32_t kKeyLeft = 0x25;
inline constexpr std::uint32_t kKeyUp = 0x26;
inline constexpr std::uint32_t kKeyRight = 0x27;
inline constexpr std::uint32_t kKeyDown = 0x28;
inline constexpr std::uint32_t kKeyInsert = 0x2D;
inline constexpr std::uint32_t kKeyDelete = 0x2E;
inline constexpr std::uint32_t kKeyHelp = 0x2F;
inline constexpr std::uint32_t kKey0 = 0x30; // '0'..'9' = 0x30..0x39
inline constexpr std::uint32_t kKeyA = 0x41; // 'A'..'Z' = 0x41..0x5A
inline constexpr std::uint32_t kKeyLeftCommand = 0x5B;  // Win
inline constexpr std::uint32_t kKeyRightCommand = 0x5C; // Win
inline constexpr std::uint32_t kKeyNumpad0 = 0x60;      // ..0x69
inline constexpr std::uint32_t kKeyMultiply = 0x6A;
inline constexpr std::uint32_t kKeyAdd = 0x6B;
inline constexpr std::uint32_t kKeySubtract = 0x6D;
inline constexpr std::uint32_t kKeyDecimal = 0x6E;
inline constexpr std::uint32_t kKeyDivide = 0x6F;
inline constexpr std::uint32_t kKeyF1 = 0x70; // ..F20 = 0x83
inline constexpr std::uint32_t kKeyLeftShift = 0xA0;
inline constexpr std::uint32_t kKeyRightShift = 0xA1;
inline constexpr std::uint32_t kKeyLeftControl = 0xA2;
inline constexpr std::uint32_t kKeyRightControl = 0xA3;
inline constexpr std::uint32_t kKeyLeftOption = 0xA4;
inline constexpr std::uint32_t kKeyRightOption = 0xA5;
inline constexpr std::uint32_t kKeySemicolon = 0xBA;    // ;:
inline constexpr std::uint32_t kKeyEqual = 0xBB;        // =+
inline constexpr std::uint32_t kKeyComma = 0xBC;        // ,<
inline constexpr std::uint32_t kKeyMinus = 0xBD;        // -_
inline constexpr std::uint32_t kKeyPeriod = 0xBE;       // .>
inline constexpr std::uint32_t kKeySlash = 0xBF;        // /?
inline constexpr std::uint32_t kKeyGrave = 0xC0;        // `~
inline constexpr std::uint32_t kKeyLeftBracket = 0xDB;  // [{
inline constexpr std::uint32_t kKeyBackslash = 0xDC;    // \|
inline constexpr std::uint32_t kKeyRightBracket = 0xDD; // ]}
inline constexpr std::uint32_t kKeyQuote = 0xDE;        // '"
inline constexpr std::uint32_t kKeyIntlBackslash = 0xE2;
} // namespace KeyCode
