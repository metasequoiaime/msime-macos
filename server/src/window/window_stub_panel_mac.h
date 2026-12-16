#pragma once

// 临时候选窗（window_stub_mac.cpp 用）的 AppKit 部分。纯 C++ 接口，只在主线程调用。
// 坐标是左上原点的全局屏幕坐标（docs/PORTING.md），y == invalid_y 表示宿主没给光标位置。

#include <string>
#include <vector>

namespace WindowStubPanel
{
void Show(const std::vector<std::wstring> &words, int selected, int x, int y, int invalid_y);
void Move(int x, int y, int invalid_y);
void Hide();
void Destroy();
// 测试用：面板当前是否显示、显示的文字。
bool IsVisible();
std::wstring Text();
} // namespace WindowStubPanel
