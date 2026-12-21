#pragma once

// 屏幕键盘到输入法前端的进程内按键通道。这个头不依赖 Windows.h，IMK 胶水层可以直接包含；
// 面板宿主（panel_host_mac）负责把它接到 PostKeyStroke。

#include <functional>

namespace msime::panels
{
struct ImeKeyStroke
{
    unsigned virtualKey = 0;
    wchar_t character = 0;
    wchar_t characterIgnoringModifiers = 0;
    bool shift = false;
    bool command = false;
    bool option = false;
    bool control = false;
};
using ImeKeyInjector = std::function<bool(const ImeKeyStroke &stroke)>;
void SetImeKeyInjector(ImeKeyInjector injector);
void ClearImeKeyInjector();
bool HasImeKeyInjector();
} // namespace msime::panels
