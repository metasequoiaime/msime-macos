#pragma once

#include <memory>
#include <windows.h>

class FloatingToolbarPresenter
{
  public:
    static FloatingToolbarPresenter &Instance();

    bool Bind(HWND hwnd);
    bool IsBound() const;
    void Present();
    // Whole-toolbar opacity (0..1) for the auto-hide fade; redraws on change.
    void SetOpacity(float opacity);
    void ApplyTheme();
    void ApplyAppearance();
    // suggestedRect: WM_DPICHANGED's recommended placement (lParam).
    void RelayoutHost(FLOAT scaleOverride = 0.0f, const RECT *suggestedRect = nullptr);
    void SyncUi(int cnEn, int doubleSingleByte, int punctuation, int englishInputMode, int capsLock,
                int japaneseInputMode);
    bool HitCaptionDrag(POINT clientPoint) const;
    // Physical px per side of transparent margin (shadow, or the stroke slack
    // when the shadow is off) that may hang off a
    // screen edge (KeepRectOnVisibleScreens' offscreenInsets), for a host of
    // the given physical size. Everything inside it is the bar and its border.
    RECT ShadowInsetsPx(int hostWidthPx, int hostHeightPx, FLOAT scale) const;
    // Whether the point is on the toolbar itself: the bar without its shadow, or for a
    // skin's image-mode toolbar the image's non-transparent pixels and the button boxes
    // (everything when the image cannot be read).
    // macOS：对应参考实现的 ShapeRegion + SetWindowRgn；点击穿透由 SetHostHitRects 实现。
    bool ShapeContains(POINT clientPoint) const;
    bool HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

  private:
    // macOS：渲染目标只在宿主的 WM_PAINT（drawRect:）期间出图。Present() 在 WM_PAINT 之外调用时让宿主立刻
    // 重画（WindowPlatform::PaintHostNow），重画时的 WM_PAINT 再经 Present() 走到这里真正画这一帧。
    void RenderFrame();
    int paintDepth_ = 0;
    FloatingToolbarPresenter();
    ~FloatingToolbarPresenter();
    FloatingToolbarPresenter(const FloatingToolbarPresenter &) = delete;
    FloatingToolbarPresenter &operator=(const FloatingToolbarPresenter &) = delete;

    void RebuildScene();
    // Rebuilds the hit rectangles for a background image drawn at this many
    // physical px, plus the button boxes at `scale` physical px per DIP.
    void UpdateShape(int imageWidthPx, int imageHeightPx, float scale);
    // Animated skin images: one timer per frame while the toolbar is on screen.
    void ScheduleAnimationFrame();
    void StopAnimationFrames();

    struct Impl;
    std::unique_ptr<Impl> impl_;
    HWND hwnd_ = nullptr;
    bool bound_ = false;
};
