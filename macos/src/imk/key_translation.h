#pragma once

// NSEvent（RawKeyEvent）→ 前端的 KeyInput。映射规则（docs/porting-log.md「按键翻译」）：
//   物理键（Carbon kVK_*）→ 参考实现的逻辑键值（KeyCode::kKey*，与 Win32 虚拟键同值）；字母键按当前
//   键盘布局给出的字母取值（与 Windows 的 VK 跟随布局一致），其余按美式键位。
//   字符取 NSEvent.characters（已应用 Shift / Caps Lock，等价于 ToUnicode）；按着 Option / Command 时取
//   charactersIgnoringModifiers；按着 Control 时与 ToUnicode 一样给控制字符（字母）或 0；功能键（方向、
//   F1…，Unicode 私用区 0xF700..0xF8FF）为 0；退格（0x7F）记作 0x08。
//   修饰键：Control → Ctrl，Option → Alt，Command → Win，Shift → Shift。
#include "core/key_input.h"
#include "imk/raw_key_event.h"

// 返回 false 表示这个事件与输入法无关（例如单独的 Fn 键）。
bool TranslateRawKeyEvent(const RawKeyEvent &event, KeyInput *out);
// 物理键 → 逻辑键值（不看字符）。未知键返回 0。
unsigned LogicalKeyForMacKeyCode(unsigned macKeyCode);
// 物理键 → 同一位置的 PC Set 1 扫描码（JIS 假名直输用）。只有主键区的字符键有，其余返回 0。
unsigned Set1ScanCodeForMacKeyCode(unsigned macKeyCode);
