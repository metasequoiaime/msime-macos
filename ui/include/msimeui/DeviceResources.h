#pragma once

#include "msimeui/apple/QuartzGraphics.h"
#include "msimeui/apple/CoreTextLayout.h"
#include "msimeui/apple/ImageIODecoding.h"
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include "msimeui/apple/AppleRef.h"

#include "AnimatedImage.h"
#include "Types.h"

namespace msimeui
{
struct CardShadow;
namespace mac
{
class ShadowWindow;
}

// What fills the backdrop rectangle of DeviceResources::SetBackdrop, after the recipe of the
// Fluent acrylic and Mica materials: a blurred source, then a luminosity layer that pins the
// brightness to the tint's (so light text stays readable over a white page, and dark text over
// a black one), then the tint's hue and saturation on top.
struct BackdropMaterial
{
    enum class Source
    {
        // The windows behind this one, blurred (acrylic).
        WindowsBehind,
        // The desktop wallpaper, blurred, regardless of the windows in between (Mica). Needs
        // Windows 11; elsewhere the windows behind are used.
        Wallpaper,
        // Liquid Glass (NSGlassEffectView, macOS 26). The system draws the refraction and the
        // edge highlight; only the tint and its opacity apply. Elsewhere acrylic is used.
        LiquidGlass,
    };
    Source source = Source::WindowsBehind;
    // Only the RGB channels are used; the two opacities say how much of it shows.
    QUARTZ_COLOR_F tint = {0.0f, 0.0f, 0.0f, 1.0f};
    float tintOpacity = 0.0f;
    float luminosityOpacity = 0.0f;

    bool operator==(const BackdropMaterial &other) const
    {
        return source == other.source && tint.r == other.tint.r && tint.g == other.tint.g && tint.b == other.tint.b &&
               tintOpacity == other.tintOpacity && luminosityOpacity == other.luminosityOpacity;
    }
    bool operator!=(const BackdropMaterial &other) const
    {
        return !(*this == other);
    }
};

class DeviceResources
{
  public:
    using AnimationClock = std::chrono::steady_clock;

    DeviceResources();
    ~DeviceResources();
    DeviceResources(const DeviceResources &) = delete;
    DeviceResources &operator=(const DeviceResources &) = delete;

    // Marks the start of a frame. Brushes not used since the previous frame become
    // evictable, and the clip stack used for culling starts over. The animation clock is
    // sampled here, so every animated image in the frame shows the same moment, and the
    // next-frame deadline starts over.
    void BeginFrame();

    // Axis-aligned clip that also feeds IsVisible(), so containers can skip children
    // that cannot reach the screen. Pair every PushClip with a PopClip.
    void PushClip(const RectF &rect, QUARTZ_ANTIALIAS_MODE mode = QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE);
    void PopClip();
    // False only when `rect` is entirely outside the current clip.
    bool IsVisible(const RectF &rect) const;

    bool EnsureFactories();
    bool EnsureForWindow(HWND hwnd);
    bool EnsureForComposition(HWND hwnd);
    // Starts creating the Direct3D device on a background thread; the next composition
    // target created in the process takes it instead of creating its own. Bringing up
    // the GPU driver takes a few hundred milliseconds, so a window that calls this early
    // gets that time back on its first frame.
    static void PrewarmComposition();
    // An opaque composition surface ignores alpha, which lets Quartz draw ClearType
    // text. Takes effect when the composition surface is next created.
    void SetCompositionOpaque(bool opaque);
    // Composes through Windows.UI.Composition instead of a DirectComposition swap chain:
    // content is drawn into a CompositionDrawingSurface, and the system acrylic
    // (HostBackdropBrush, the blurred desktop behind the window) can fill a rounded
    // rectangle under it, see SetBackdrop. Content and backdrop shape go out in the same
    // compositor commit, so a backdrop that follows a resizing card stays aligned with it;
    // a swap chain present and a compositor commit are separate and visibly drift apart.
    // Takes effect when the composition surface is next created. Needs Windows 10 1903;
    // EnsureForComposition fails where it is missing.
    void SetBackdropComposition(bool enabled);
    bool UsesBackdropComposition() const;
    // Rounded rectangle, in DIPs in the coordinates the scene draws in, that the backdrop
    // fills. Call it inside a frame so it lands in the same commit as the content; an
    // empty rect hides the backdrop. `opacity` (0–1) fades the backdrop with the content when
    // the caller fades the whole window. Ignored outside backdrop composition.
    void SetBackdrop(const RectF &rectDips, float radiusDips, float opacity = 1.0f);
    // Material of the backdrop; kept across surface recreation. The default, both opacities
    // 0, shows the blurred source as it is.
    void SetBackdropMaterial(const BackdropMaterial &material);
    // macOS：把 Card 的阴影画到宿主窗口下面一个不接收鼠标的伴随窗口里，点在阴影上落到后面的窗口。阴影随
    // Present() 提交，跟着宿主窗口移动、显示和隐藏。嵌套弹层（Popup）的阴影要落在下面的卡片上，仍画在原处。
    void SetShadowWindowEnabled(bool enabled);
    // 整窗淡入淡出时阴影跟着用的不透明度（0–1）。
    void SetShadowWindowOpacity(float opacity);
    // Card 用：阴影交给伴随窗口时返回 true，返回 false 时由调用方自己画。
    bool TakeShadow(const CardShadow &shadow);
    // Opens and closes a frame on the current target. In backdrop composition the device
    // context only exists between the two, so fetch GetRenderTarget() after BeginDraw.
    // EndDraw returns QUARTZERR_RECREATE_TARGET when the device has to be recreated.
    bool BeginDraw();
    HRESULT EndDraw();
    void Resize(UINT width, UINT height);
    void DiscardTarget();
    HRESULT Present();

    /// Rendering DPI override for windows whose system DPI diverges from the
    /// content's true scale (e.g. an RDP session syncs the client's display
    /// scaling into the session's DPI metadata while the focused application
    /// still renders at 96 DPI). Pass 0 (or any non-positive value) to clear
    /// the override and fall back to GetDpiForWindow(hwnd). While set, the
    /// override is the single DPI source so window sizing and rendering stay
    /// on the same scale; a live render target is re-DPI'd immediately
    /// because target recreation can be skipped for same-size compositions.
    void SetDpiOverride(FLOAT dpi);
    QuartzRenderTarget *GetRenderTarget() const;
    QuartzDeviceContext *GetDeviceContext() const;
    CoreTextFactory *GetCoreTextFactory() const;
    QuartzSolidColorBrush *GetSolidColorBrush(const QUARTZ_COLOR_F &color);
    CoreTextFormat *GetTextFormat(const std::wstring &fontFamily, float fontSize, CORETEXT_FONT_WEIGHT fontWeight,
                                     CORETEXT_TEXT_ALIGNMENT textAlignment, CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment,
                                     CORETEXT_WORD_WRAPPING wordWrapping);
    QuartzBitmap *GetBitmapFromFile(const std::wstring &filePath, QUARTZ_SIZE_F *size = nullptr);
    // Like GetBitmapFromFile, but an animated image (APNG, animated GIF, multi-frame WebP)
    // returns the frame for the current animation time and moves GetNextAnimationDeadline()
    // to the moment that frame changes. Still images take the GetBitmapFromFile path. Sizes
    // are in DIPs at 96 DPI, one DIP per image pixel, the same as GetBitmapFromFile.
    QuartzBitmap *GetImageFrame(const std::wstring &filePath, QUARTZ_SIZE_F *size = nullptr);
    // Drops every decoded image, still and animated, so files changed on disk are read again.
    void ClearImageCaches();
    // Off: images are drawn still, as GetBitmapFromFile decodes them (the APNG default image,
    // the first GIF frame), and ask for no further frames. Hosts turn this off when the system
    // asks for reduced motion.
    void SetAnimationsEnabled(bool enabled);
    bool AreAnimationsEnabled() const;
    // Animations measure their elapsed time from this point; moving it restarts them all.
    void SetAnimationEpoch(AnimationClock::time_point epoch);
    // Overrides the time BeginFrame sampled, for hosts that keep their own frame clock.
    void SetFrameTime(AnimationClock::time_point now);
    // Earliest moment an animated image drawn since BeginFrame changes; empty when nothing
    // drawn is animating. Hosts schedule their next frame for it.
    std::optional<AnimationClock::time_point> GetNextAnimationDeadline() const;
    // GPU memory all animated images may take together (every frame is a bitmap). An
    // animation that does not fit on its own is shown still; others evict the least
    // recently drawn animation.
    void SetAnimatedBitmapBudget(size_t bytes);
    size_t GetAnimatedBitmapBytes() const;
    // Rasterizes an SVG document (UTF-8 markup) at `sizeDips` for the current DPI and
    // caches the bitmap. Needs QuartzDeviceContext5 (Windows 10 1703+); null otherwise.
    QuartzBitmap *GetSvgBitmap(const std::string &markup, const SizeF &sizeDips);
    bool UsesComposition() const;

  private:
    struct BrushCacheEntry
    {
        msimeui::apple::AppleRef<QuartzSolidColorBrush> brush;
        uint64_t lastFrame = 0;
    };

    struct SvgCacheEntry
    {
        size_t markupHash = 0;
        std::string markup;
        SizeF size = {};
        float dpi = 0.0f;
        msimeui::apple::AppleRef<QuartzBitmap> bitmap;
    };

    struct TextFormatCacheEntry
    {
        std::wstring fontFamily;
        float fontSize = 0.0f;
        CORETEXT_FONT_WEIGHT fontWeight = CORETEXT_FONT_WEIGHT_NORMAL;
        CORETEXT_TEXT_ALIGNMENT textAlignment = CORETEXT_TEXT_ALIGNMENT_LEADING;
        CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment = CORETEXT_PARAGRAPH_ALIGNMENT_NEAR;
        CORETEXT_WORD_WRAPPING wordWrapping = CORETEXT_WORD_WRAPPING_WRAP;
        msimeui::apple::AppleRef<CoreTextFormat> format;
    };

    struct BitmapCacheEntry
    {
        std::wstring filePath;
        QUARTZ_SIZE_F size = {};
        msimeui::apple::AppleRef<QuartzBitmap> bitmap;
    };

    struct AnimatedBitmapEntry
    {
        std::wstring filePath;
        QUARTZ_SIZE_F size = {};
        std::vector<msimeui::apple::AppleRef<QuartzBitmap>> frames;
        AnimationTimeline timeline;
        size_t bytes = 0;
        uint64_t lastFrame = 0;
    };

    AnimatedBitmapEntry *FindOrLoadAnimation(const std::wstring &filePath);
    void RememberStillImage(const std::wstring &filePath);
    void TrimAnimatedBitmaps(size_t incoming);

    static constexpr size_t kMaxCachedBitmaps = 4;
    static constexpr size_t kDefaultAnimatedBitmapBudget = 64ULL * 1024 * 1024;
    static constexpr size_t kMaxRememberedStillImages = 64;
    static constexpr size_t kMaxCachedSvgBitmaps = 96;
    // Animated colors produce a new brush every frame; past this many, brushes left
    // over from earlier frames are dropped.
    static constexpr size_t kBrushCacheSoftLimit = 256;

    static uint64_t ColorKey(const QUARTZ_COLOR_F &color);
    void TrimBrushCache();
    // macOS：窗口渲染目标的 DPI = 96 × backing scale（DPI 覆盖值按它相对 96 的比例再乘上去）。
    FLOAT DpiForHwnd() const;

    FLOAT dpiOverride_ = 0.0f;

    HWND hwnd_ = nullptr;
    bool composition_ = false;
    bool compositionOpaque_ = false;
    bool backdropComposition_ = false;
    BackdropMaterial backdropMaterial_;
    std::unique_ptr<mac::ShadowWindow> shadowWindow_;
    float shadowWindowOpacity_ = 1.0f;

    msimeui::apple::AppleRef<QuartzFactory> quartzFactory_;
    msimeui::apple::AppleRef<QuartzFactory1> quartzFactory1_;
    msimeui::apple::AppleRef<CoreTextFactory> coreTextFactory_;
    msimeui::apple::AppleRef<ImageIOImagingFactory> imageIOFactory_;
    // 宿主窗口上的渲染目标；它同时也是设备上下文（QuartzDeviceContext5）。
    msimeui::apple::AppleRef<QuartzHwndRenderTarget> hwndRenderTarget_;
    msimeui::apple::AppleRef<QuartzDeviceContext> deviceContext_;
    std::unordered_map<uint64_t, BrushCacheEntry> brushCache_;
    uint64_t frame_ = 0;
    std::vector<TextFormatCacheEntry> textFormatCache_;
    std::vector<BitmapCacheEntry> bitmapCache_;
    std::vector<SvgCacheEntry> svgCache_;
    std::vector<RectF> clipStack_;
    // Animated images, decoded once per device. Paths found to be still images are
    // remembered so they are not probed again; that is a property of the file, not of
    // the device, so it survives DiscardTarget.
    std::vector<AnimatedBitmapEntry> animatedCache_;
    std::vector<std::wstring> stillImagePaths_;
    size_t animatedBytes_ = 0;
    size_t animatedBudget_ = kDefaultAnimatedBitmapBudget;
    bool animationsEnabled_ = true;
    AnimationClock::time_point animationEpoch_ = AnimationClock::now();
    std::optional<AnimationClock::time_point> frameTime_;
    std::optional<AnimationClock::time_point> nextAnimationDeadline_;
};
} // namespace msimeui
