#pragma once

#include "msimeui/DeviceResources.h"
#include "msimeui/Layout.h"

#include <vector>

namespace msimeui::mac
{
// 卡片阴影的伴随窗口：紧贴在宿主窗口下面、完全不接收鼠标，阴影超出宿主窗口时比它大。阴影是半透明像素，画在宿主窗口里会被
// WindowServer 当成窗口的一部分而挡住点击；单独一个窗口就不会。DeviceResources::SetShadowWindowEnabled 用它。
class ShadowWindow
{
  public:
    ShadowWindow() = default;
    ~ShadowWindow();
    ShadowWindow(const ShadowWindow &) = delete;
    ShadowWindow &operator=(const ShadowWindow &) = delete;

    // 这一帧的一个阴影，坐标与宿主窗口的内容相同。
    void Add(const CardShadow &shadow);
    // 一帧结束：对齐宿主窗口，阴影变了才重画。这一帧没有阴影时藏起来。
    void Commit(HWND host, FLOAT dpiOverride, float opacity);

  private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    void Paint();

    HWND hwnd_ = nullptr;
    DeviceResources resources_;
    std::vector<CardShadow> pending_;
    std::vector<CardShadow> shadows_;
    std::vector<ShadowCache> caches_;
    FLOAT dpiOverride_ = 0.0f;
};
} // namespace msimeui::mac
