#pragma once

#include <memory>
#include <windows.h>

class TrayMenuPresenter
{
  public:
    static TrayMenuPresenter &Instance();

    bool Bind(HWND hwnd);
    bool IsBound() const;
    bool IsOpenToUser() const;
    void ShowFromLangBar();
    void Hide();
    void Present();
    void SyncFloatingToolbarToggle();
    void ApplyTheme();
    bool HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

  private:
    // macOS：渲染目标只在宿主的 WM_PAINT（drawRect:）期间出图。Present() 在 WM_PAINT 之外调用时让宿主立刻
    // 重画（WindowPlatform::PaintHostNow），重画时的 WM_PAINT 再经 Present() 走到这里真正画这一帧。
    void RenderFrame();
    int paintDepth_ = 0;
    TrayMenuPresenter();
    ~TrayMenuPresenter();
    TrayMenuPresenter(const TrayMenuPresenter &) = delete;
    TrayMenuPresenter &operator=(const TrayMenuPresenter &) = delete;

    void RebuildScene();
    void PlaceAndShow(float widthDip, float heightDip);
    void OpenSchemeSubmenu();
    void CloseSchemeSubmenu();
    bool ExpandHostForSubmenu();
    void RestoreHostAfterSubmenu();

    struct Impl;
    std::unique_ptr<Impl> impl_;
    HWND hwnd_ = nullptr;
    bool bound_ = false;
    bool openToUser_ = false;
};
