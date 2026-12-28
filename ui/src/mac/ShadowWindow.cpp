#include "ShadowWindow.h"

#include "msimeui/mac/HostWindow.h"

#include <algorithm>
#include <cmath>
#include <windows.h>

namespace msimeui::mac
{
ShadowWindow::~ShadowWindow()
{
    if (hwnd_)
    {
        DestroyWindow(hwnd_);
    }
}

void ShadowWindow::Add(const CardShadow &shadow)
{
    pending_.push_back(shadow);
}

void ShadowWindow::Commit(HWND host, FLOAT dpiOverride, float opacity)
{
    std::vector<CardShadow> shadows;
    shadows.swap(pending_);
    RECT rect{};
    if (!GetWindowRect(host, &rect))
    {
        return;
    }
    if (shadows.empty())
    {
        SetHostShadowWindow(host, hwnd_, false, 0.0f);
        return;
    }
    // 宿主窗口不用给阴影留边，伸出去的部分由这个窗口兜住。
    const float scale = dpiOverride > 0.0f ? dpiOverride / 96.0f : 1.0f;
    const RECT client = rect;
    for (const CardShadow &shadow : shadows)
    {
        const RectF extent = CardShadowExtent(shadow);
        rect.left = (std::min)(rect.left, client.left + static_cast<LONG>(std::floor(extent.x * scale)));
        rect.top = (std::min)(rect.top, client.top + static_cast<LONG>(std::floor(extent.y * scale)));
        rect.right = (std::max)(rect.right,
                                client.left + static_cast<LONG>(std::ceil((extent.x + extent.width) * scale)));
        rect.bottom = (std::max)(rect.bottom,
                                 client.top + static_cast<LONG>(std::ceil((extent.y + extent.height) * scale)));
    }
    for (CardShadow &shadow : shadows)
    {
        shadow.bounds.x += static_cast<float>(client.left - rect.left) / scale;
        shadow.bounds.y += static_cast<float>(client.top - rect.top) / scale;
    }
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    bool changed = false;
    if (!hwnd_)
    {
        hwnd_ = CreateHostWindow(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, L"", WS_POPUP,
                                 rect.left, rect.top, width, height, nullptr, &ShadowWindow::WindowProc, this);
        if (!hwnd_)
        {
            return;
        }
        changed = true;
    }
    RECT current{};
    GetWindowRect(hwnd_, &current);
    if (current.left != rect.left || current.top != rect.top || current.right != rect.right ||
        current.bottom != rect.bottom)
    {
        changed |= current.right - current.left != width || current.bottom - current.top != height;
        SetWindowPos(hwnd_, nullptr, rect.left, rect.top, width, height,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
    if (changed || shadows != shadows_ || dpiOverride != dpiOverride_)
    {
        shadows_ = std::move(shadows);
        dpiOverride_ = dpiOverride;
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
    }
    SetHostShadowWindow(host, hwnd_, true, opacity);
}

LRESULT CALLBACK ShadowWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message == WM_NCCREATE)
    {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW *>(lParam)->lpCreateParams));
        return TRUE;
    }
    auto *self = reinterpret_cast<ShadowWindow *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && message == WM_PAINT)
    {
        self->Paint();
        return 0;
    }
    if (self && message == WM_NCDESTROY)
    {
        // 宿主窗口销毁时会一起销毁它。
        self->hwnd_ = nullptr;
        self->resources_.DiscardTarget();
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void ShadowWindow::Paint()
{
    if (!hwnd_)
    {
        return; // 还在创建
    }
    resources_.SetDpiOverride(dpiOverride_);
    if (!resources_.EnsureForComposition(hwnd_) || !resources_.BeginDraw())
    {
        return;
    }
    QuartzRenderTarget *target = resources_.GetRenderTarget();
    target->Clear(Quartz::ColorF(0, 0.0f));
    caches_.resize(shadows_.size());
    for (size_t i = 0; i < shadows_.size(); ++i)
    {
        DrawCardShadow(target, caches_[i], shadows_[i]);
    }
    if (resources_.EndDraw() == QUARTZERR_RECREATE_TARGET)
    {
        resources_.DiscardTarget();
    }
}
} // namespace msimeui::mac
