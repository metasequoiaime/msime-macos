#include "msimeui/DeviceResources.h"

#include "msimeui/Fonts.h"
#include "msimeui/mac/HostWindow.h"

#include "apple/apple_internal.h"
#include "mac/ShadowWindow.h"

#include <algorithm>
#include <cmath>
#include "msimeui/apple/QuartzGraphics.h"
#include <functional>
#include <iterator>
#include "msimeui/apple/AppleRef.h"
#include <windows.h>

// macOS：窗口渲染目标与设备上下文由 ui/src/apple 在 CoreGraphics 上实现，画在宿主窗口的 drawRect: 里。
// DirectComposition / Windows.UI.Composition 都没有对应物：“合成渲染”与窗口目标是同一条路径，
// 毛玻璃背景（SetBackdrop）是宿主窗口内容视图下面的 NSVisualEffectView，液态玻璃是同一位置的 NSGlassEffectView。
namespace msimeui
{
namespace
{
uint64_t QuantizeChannel(float value)
{
    return static_cast<uint64_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 65535.0f));
}

RectF IntersectRect(const RectF &lhs, const RectF &rhs)
{
    const float left = (std::max)(lhs.x, rhs.x);
    const float top = (std::max)(lhs.y, rhs.y);
    const float right = (std::min)(lhs.x + lhs.width, rhs.x + rhs.width);
    const float bottom = (std::min)(lhs.y + lhs.height, rhs.y + rhs.height);
    return {left, top, (std::max)(right - left, 0.0f), (std::max)(bottom - top, 0.0f)};
}

} // namespace

DeviceResources::DeviceResources() = default;

DeviceResources::~DeviceResources() = default;

void DeviceResources::PrewarmComposition()
{
    // 没有要预热的 GPU 设备：CoreGraphics 的绘制直接进窗口的 backing store。
}

uint64_t DeviceResources::ColorKey(const QUARTZ_COLOR_F &color)
{
    return (QuantizeChannel(color.r) << 48) | (QuantizeChannel(color.g) << 32) | (QuantizeChannel(color.b) << 16) |
           QuantizeChannel(color.a);
}

void DeviceResources::BeginFrame()
{
    ++frame_;
    clipStack_.clear();
    TrimBrushCache();
    frameTime_ = AnimationClock::now();
    nextAnimationDeadline_.reset();
}

void DeviceResources::SetAnimationsEnabled(bool enabled)
{
    animationsEnabled_ = enabled;
    if (!enabled)
    {
        nextAnimationDeadline_.reset();
    }
}

bool DeviceResources::AreAnimationsEnabled() const
{
    return animationsEnabled_;
}

void DeviceResources::SetAnimationEpoch(AnimationClock::time_point epoch)
{
    animationEpoch_ = epoch;
}

void DeviceResources::SetFrameTime(AnimationClock::time_point now)
{
    frameTime_ = now;
}

std::optional<DeviceResources::AnimationClock::time_point> DeviceResources::GetNextAnimationDeadline() const
{
    return nextAnimationDeadline_;
}

void DeviceResources::ClearImageCaches()
{
    bitmapCache_.clear();
    animatedCache_.clear();
    animatedBytes_ = 0;
    stillImagePaths_.clear();
}

void DeviceResources::SetAnimatedBitmapBudget(size_t bytes)
{
    animatedBudget_ = bytes;
    TrimAnimatedBitmaps(0);
}

size_t DeviceResources::GetAnimatedBitmapBytes() const
{
    return animatedBytes_;
}

void DeviceResources::RememberStillImage(const std::wstring &filePath)
{
    if (std::find(stillImagePaths_.begin(), stillImagePaths_.end(), filePath) != stillImagePaths_.end())
    {
        return;
    }
    if (stillImagePaths_.size() >= kMaxRememberedStillImages)
    {
        stillImagePaths_.erase(stillImagePaths_.begin());
    }
    stillImagePaths_.push_back(filePath);
}

void DeviceResources::TrimAnimatedBitmaps(size_t incoming)
{
    // Least recently drawn first. Bitmaps already handed to the render target this frame stay
    // alive inside Quartz until the batch is flushed, so dropping our reference is safe.
    while (!animatedCache_.empty() && animatedBytes_ + incoming > animatedBudget_)
    {
        auto oldest = std::min_element(
            animatedCache_.begin(), animatedCache_.end(),
            [](const AnimatedBitmapEntry &a, const AnimatedBitmapEntry &b) { return a.lastFrame < b.lastFrame; });
        animatedBytes_ -= oldest->bytes;
        animatedCache_.erase(oldest);
    }
}

DeviceResources::AnimatedBitmapEntry *DeviceResources::FindOrLoadAnimation(const std::wstring &filePath)
{
    for (auto &entry : animatedCache_)
    {
        if (entry.filePath == filePath)
        {
            return &entry;
        }
    }
    if (std::find(stillImagePaths_.begin(), stillImagePaths_.end(), filePath) != stillImagePaths_.end())
    {
        return nullptr;
    }
    QuartzRenderTarget *target = GetRenderTarget();
    if (!target || !imageIOFactory_)
    {
        return nullptr;
    }
    // A cheap look at the container first: still images never pay for a full decode here.
    if (!AnimatedImage::MayBeAnimated(imageIOFactory_.Get(), filePath))
    {
        RememberStillImage(filePath);
        return nullptr;
    }
    std::optional<AnimatedImage> image = AnimatedImage::DecodeFile(imageIOFactory_.Get(), filePath);
    // Malformed animations decode to their still frame; an animation larger than the whole
    // budget is shown still rather than evicting everything else.
    if (!image || !image->IsAnimated() || image->DecodedBytes() > animatedBudget_)
    {
        RememberStillImage(filePath);
        return nullptr;
    }
    AnimatedBitmapEntry entry;
    entry.filePath = filePath;
    entry.timeline = image->Timeline();
    entry.bytes = static_cast<size_t>(image->DecodedBytes());
    const QUARTZ_BITMAP_PROPERTIES properties = Quartz::BitmapProperties(
        Quartz::PixelFormat(QUARTZ_FORMAT_B8G8R8A8_UNORM, QUARTZ_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    for (size_t index = 0; index < image->FrameCount(); ++index)
    {
        msimeui::apple::AppleRef<QuartzBitmap> bitmap;
        if (FAILED(target->CreateBitmap(Quartz::SizeU(image->Width(), image->Height()), image->FramePixels(index).data(),
                                        image->Width() * 4, &properties, bitmap.GetAddressOf())))
        {
            return nullptr;
        }
        entry.frames.push_back(std::move(bitmap));
    }
    entry.size = Quartz::SizeF(static_cast<float>(image->Width()), static_cast<float>(image->Height()));
    TrimAnimatedBitmaps(entry.bytes);
    animatedBytes_ += entry.bytes;
    animatedCache_.push_back(std::move(entry));
    return &animatedCache_.back();
}

QuartzBitmap *DeviceResources::GetImageFrame(const std::wstring &filePath, QUARTZ_SIZE_F *size)
{
    if (filePath.empty() || !GetRenderTarget())
    {
        return nullptr;
    }
    // Without animations an image is exactly what a still decoder shows: the APNG default image,
    // the first GIF frame. Nothing animated is decoded or kept on the GPU for it.
    if (!animationsEnabled_)
    {
        return GetBitmapFromFile(filePath, size);
    }
    AnimatedBitmapEntry *entry = FindOrLoadAnimation(filePath);
    if (!entry)
    {
        return GetBitmapFromFile(filePath, size);
    }
    entry->lastFrame = frame_;
    if (size)
    {
        *size = entry->size;
    }
    const AnimationClock::time_point now = frameTime_.value_or(AnimationClock::now());
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - animationEpoch_).count();
    const AnimationTimeline::Sample sample =
        entry->timeline.SampleAt(static_cast<uint64_t>((std::max)(elapsed, static_cast<decltype(elapsed)>(0))));
    if (sample.nextChangeMs)
    {
        const AnimationClock::time_point deadline =
            animationEpoch_ + std::chrono::milliseconds(static_cast<int64_t>(*sample.nextChangeMs));
        if (!nextAnimationDeadline_ || deadline < *nextAnimationDeadline_)
        {
            nextAnimationDeadline_ = deadline;
        }
    }
    return entry->frames[(std::min)(sample.frameIndex, entry->frames.size() - 1)].Get();
}

void DeviceResources::TrimBrushCache()
{
    if (brushCache_.size() <= kBrushCacheSoftLimit)
    {
        return;
    }
    // Only brushes untouched in the current frame go: a caller may still hold one it
    // fetched a moment ago.
    for (auto it = brushCache_.begin(); it != brushCache_.end();)
    {
        it = it->second.lastFrame + 1 < frame_ ? brushCache_.erase(it) : std::next(it);
    }
}

void DeviceResources::PushClip(const RectF &rect, QUARTZ_ANTIALIAS_MODE mode)
{
    if (QuartzRenderTarget *target = GetRenderTarget())
    {
        target->PushAxisAlignedClip(Quartz::RectF(rect.x, rect.y, rect.x + rect.width, rect.y + rect.height), mode);
    }
    clipStack_.push_back(clipStack_.empty() ? rect : IntersectRect(clipStack_.back(), rect));
}

void DeviceResources::PopClip()
{
    if (clipStack_.empty())
    {
        return;
    }
    clipStack_.pop_back();
    if (QuartzRenderTarget *target = GetRenderTarget())
    {
        target->PopAxisAlignedClip();
    }
}

bool DeviceResources::IsVisible(const RectF &rect) const
{
    if (clipStack_.empty())
    {
        return true;
    }
    const RectF &clip = clipStack_.back();
    return rect.x < clip.x + clip.width && rect.x + rect.width > clip.x && rect.y < clip.y + clip.height &&
           rect.y + rect.height > clip.y;
}

FLOAT DeviceResources::DpiForHwnd() const
{
    // 覆盖值和 Windows 一样替代“系统 DPI”（96）；再乘上窗口的 backing scale 得到渲染目标的设备 DPI。
    const float scale = dpiOverride_ > 0.0f ? dpiOverride_ / 96.0f : 1.0f;
    double backing = 1.0;
    msimeui::apple::HostSurface surface;
    if (hwnd_ && msimeui::apple::GetHostSurface(hwnd_, &surface))
    {
        backing = surface.backingScale;
    }
    return static_cast<FLOAT>(96.0 * backing * scale);
}

void DeviceResources::SetDpiOverride(FLOAT dpi)
{
    const FLOAT normalized = dpi > 0.0f ? dpi : 0.0f;
    if (normalized == dpiOverride_)
    {
        return;
    }
    dpiOverride_ = normalized;
    if (hwndRenderTarget_)
    {
        const FLOAT effective = DpiForHwnd();
        hwndRenderTarget_->SetDpi(effective, effective);
    }
}

bool DeviceResources::EnsureFactories()
{
    if (!quartzFactory_)
    {
        msimeui::apple::AppleRef<QuartzFactory1> factory1;
        if (FAILED(QuartzCreateFactory(QUARTZ_FACTORY_TYPE_SINGLE_THREADED, factory1.GetAddressOf())))
        {
            return false;
        }
        quartzFactory1_ = factory1;
        quartzFactory_ = factory1;
    }
    if (!coreTextFactory_)
    {
        if (FAILED(CoreTextCreateFactory(CORETEXT_FACTORY_TYPE_SHARED, __uuidof(CoreTextFactory),
                                       reinterpret_cast<IUnknown **>(coreTextFactory_.GetAddressOf()))))
        {
            return false;
        }
    }
    if (!imageIOFactory_)
    {
        if (FAILED(CoCreateInstance(CLSID_ImageIOImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(imageIOFactory_.GetAddressOf()))))
        {
            return false;
        }
    }
    return true;
}

bool DeviceResources::EnsureForWindow(HWND hwnd)
{
    if (hwnd_ != hwnd)
    {
        DiscardTarget();
    }
    hwnd_ = hwnd;
    composition_ = false;
    if (!EnsureFactories() || !hwnd)
    {
        return false;
    }
    if (!hwndRenderTarget_)
    {
        RECT rc = {};
        GetClientRect(hwnd, &rc);
        const auto size = Quartz::SizeU(static_cast<UINT32>((std::max)(rc.right, LONG{1})),
                                      static_cast<UINT32>((std::max)(rc.bottom, LONG{1})));
        if (FAILED(quartzFactory_->CreateHwndRenderTarget(Quartz::RenderTargetProperties(),
                                                       Quartz::HwndRenderTargetProperties(hwnd, size),
                                                       hwndRenderTarget_.GetAddressOf())) ||
            FAILED(hwndRenderTarget_.As(&deviceContext_)))
        {
            hwndRenderTarget_.Reset();
            deviceContext_.Reset();
            return false;
        }
    }
    const FLOAT dpi = DpiForHwnd();
    hwndRenderTarget_->SetDpi(dpi, dpi);
    return true;
}

bool DeviceResources::EnsureForComposition(HWND hwnd)
{
    const bool ok = EnsureForWindow(hwnd);
    composition_ = ok;
    return ok;
}

void DeviceResources::SetCompositionOpaque(bool opaque)
{
    compositionOpaque_ = opaque;
}

void DeviceResources::SetBackdropComposition(bool enabled)
{
    if (backdropComposition_ == enabled)
    {
        return;
    }
    backdropComposition_ = enabled;
    if (!enabled && hwnd_)
    {
        mac::SetHostBackdrop(hwnd_, 0, 0, 0, 0, 0, false, 0.0f);
    }
}

bool DeviceResources::UsesBackdropComposition() const
{
    return backdropComposition_;
}

void DeviceResources::SetBackdropMaterial(const BackdropMaterial &material)
{
    backdropMaterial_ = material;
}

void DeviceResources::SetBackdrop(const RectF &rectDips, float radiusDips, float opacity)
{
    if (!backdropComposition_ || !hwnd_)
    {
        return;
    }
    opacity = std::clamp(opacity, 0.0f, 1.0f);
    // 毛玻璃的明暗跟着染色：深色染色用深色材质。
    const QUARTZ_COLOR_F &tint = backdropMaterial_.tint;
    const float luminance = 0.2126f * tint.r + 0.7152f * tint.g + 0.0722f * tint.b;
    const bool glass = backdropMaterial_.source == BackdropMaterial::Source::LiquidGlass;
    const bool dark =
        (glass || backdropMaterial_.tintOpacity > 0.0f || backdropMaterial_.luminosityOpacity > 0.0f) &&
        luminance < 0.5f;
    const mac::HostGlassTint glassTint = {tint.r, tint.g, tint.b,
                                         std::clamp(backdropMaterial_.tintOpacity, 0.0f, 1.0f)};
    const float width = opacity > 0.0f ? rectDips.width : 0.0f;
    const float height = opacity > 0.0f ? rectDips.height : 0.0f;
    mac::SetHostBackdrop(hwnd_, rectDips.x, rectDips.y, width, height, (std::max)(radiusDips, 0.0f), dark, opacity,
                         glass ? &glassTint : nullptr);
}

void DeviceResources::SetShadowWindowEnabled(bool enabled)
{
    if (!enabled)
    {
        shadowWindow_.reset();
    }
    else if (!shadowWindow_)
    {
        shadowWindow_ = std::make_unique<mac::ShadowWindow>();
    }
}

void DeviceResources::SetShadowWindowOpacity(float opacity)
{
    shadowWindowOpacity_ = std::clamp(opacity, 0.0f, 1.0f);
}

bool DeviceResources::TakeShadow(const CardShadow &shadow)
{
    if (!shadowWindow_)
    {
        return false;
    }
    shadowWindow_->Add(shadow);
    return true;
}

bool DeviceResources::BeginDraw()
{
    QuartzRenderTarget *target = GetRenderTarget();
    if (!target)
    {
        return false;
    }
    target->BeginDraw();
    return true;
}

HRESULT DeviceResources::EndDraw()
{
    QuartzRenderTarget *target = GetRenderTarget();
    return target ? target->EndDraw() : S_OK;
}

void DeviceResources::Resize(UINT, UINT)
{
    // 渲染目标的大小始终是窗口客户区的大小。
}

void DeviceResources::DiscardTarget()
{
    hwndRenderTarget_.Reset();
    deviceContext_.Reset();
    brushCache_.clear();
    bitmapCache_.clear();
    svgCache_.clear();
    animatedCache_.clear();
    animatedBytes_ = 0;
    clipStack_.clear();
    composition_ = false;
}

HRESULT DeviceResources::Present()
{
    // drawRect: 结束时 AppKit 提交这一帧。
    if (shadowWindow_)
    {
        shadowWindow_->Commit(hwnd_, dpiOverride_, shadowWindowOpacity_);
    }
    return S_OK;
}

QuartzRenderTarget *DeviceResources::GetRenderTarget() const
{
    return deviceContext_.Get();
}

QuartzDeviceContext *DeviceResources::GetDeviceContext() const
{
    return deviceContext_.Get();
}

bool DeviceResources::UsesComposition() const
{
    return composition_;
}

CoreTextFactory *DeviceResources::GetCoreTextFactory() const
{
    return coreTextFactory_.Get();
}

QuartzSolidColorBrush *DeviceResources::GetSolidColorBrush(const QUARTZ_COLOR_F &color)
{
    QuartzRenderTarget *target = GetRenderTarget();
    if (!target)
    {
        return nullptr;
    }

    const uint64_t key = ColorKey(color);
    auto found = brushCache_.find(key);
    if (found != brushCache_.end() && found->second.brush)
    {
        found->second.lastFrame = frame_;
        return found->second.brush.Get();
    }

    BrushCacheEntry entry;
    entry.lastFrame = frame_;
    if (FAILED(target->CreateSolidColorBrush(color, entry.brush.GetAddressOf())))
    {
        return nullptr;
    }

    QuartzSolidColorBrush *brush = entry.brush.Get();
    brushCache_[key] = std::move(entry);
    return brush;
}

CoreTextFormat *DeviceResources::GetTextFormat(const std::wstring &fontFamily, float fontSize,
                                                  CORETEXT_FONT_WEIGHT fontWeight, CORETEXT_TEXT_ALIGNMENT textAlignment,
                                                  CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment,
                                                  CORETEXT_WORD_WRAPPING wordWrapping)
{
    if (!coreTextFactory_)
    {
        return nullptr;
    }

    for (auto &entry : textFormatCache_)
    {
        if (entry.fontFamily == fontFamily && entry.fontSize == fontSize && entry.fontWeight == fontWeight &&
            entry.textAlignment == textAlignment && entry.paragraphAlignment == paragraphAlignment &&
            entry.wordWrapping == wordWrapping && entry.format)
        {
            return entry.format.Get();
        }
    }

    TextFormatCacheEntry entry;
    entry.fontFamily = fontFamily;
    entry.fontSize = fontSize;
    entry.fontWeight = fontWeight;
    entry.textAlignment = textAlignment;
    entry.paragraphAlignment = paragraphAlignment;
    entry.wordWrapping = wordWrapping;
    if (FAILED(coreTextFactory_->CreateTextFormat(entry.fontFamily.c_str(), nullptr, entry.fontWeight,
                                                CORETEXT_FONT_STYLE_NORMAL, CORETEXT_FONT_STRETCH_NORMAL, entry.fontSize,
                                                L"", entry.format.GetAddressOf())))
    {
        if (FAILED(coreTextFactory_->CreateTextFormat(L"Microsoft YaHei", nullptr, entry.fontWeight,
                                                    CORETEXT_FONT_STYLE_NORMAL, CORETEXT_FONT_STRETCH_NORMAL,
                                                    entry.fontSize, L"", entry.format.GetAddressOf())))
        {
            return nullptr;
        }
    }

    entry.format->SetTextAlignment(entry.textAlignment);
    entry.format->SetParagraphAlignment(entry.paragraphAlignment);
    entry.format->SetWordWrapping(entry.wordWrapping);
    ApplyUiFontFallback(coreTextFactory_.Get(), entry.format.Get());
    textFormatCache_.push_back(std::move(entry));
    return textFormatCache_.back().format.Get();
}

QuartzBitmap *DeviceResources::GetBitmapFromFile(const std::wstring &filePath, QUARTZ_SIZE_F *size)
{
    QuartzRenderTarget *target = GetRenderTarget();
    if (!target || !imageIOFactory_ || filePath.empty())
    {
        return nullptr;
    }

    for (auto it = bitmapCache_.begin(); it != bitmapCache_.end(); ++it)
    {
        if (it->filePath == filePath && it->bitmap)
        {
            // 命中的挪到末尾，末尾即最近使用；淘汰从头部开始。
            if (std::next(it) != bitmapCache_.end())
            {
                std::rotate(it, std::next(it), bitmapCache_.end());
            }
            if (size)
            {
                *size = bitmapCache_.back().size;
            }
            return bitmapCache_.back().bitmap.Get();
        }
    }

    msimeui::apple::AppleRef<ImageIOBitmapDecoder> decoder;
    if (FAILED(imageIOFactory_->CreateDecoderFromFilename(filePath.c_str(), nullptr, GENERIC_READ,
                                                      ImageIODecodeMetadataCacheOnLoad, decoder.GetAddressOf())))
    {
        return nullptr;
    }

    msimeui::apple::AppleRef<ImageIOBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.GetAddressOf())))
    {
        return nullptr;
    }

    msimeui::apple::AppleRef<ImageIOFormatConverter> converter;
    if (FAILED(imageIOFactory_->CreateFormatConverter(converter.GetAddressOf())) ||
        FAILED(converter->Initialize(frame.Get(), ImageIOPixelFormat32bppPBGRA, ImageIOBitmapDitherTypeNone, nullptr, 0.0,
                                     ImageIOBitmapPaletteTypeMedianCut)))
    {
        return nullptr;
    }

    // 先把像素解进内存里的 ImageIO 位图再建 Quartz 位图：直接拿解码器建的 Quartz 位图会一直引用解码器，
    // 缓存期间文件句柄不放，皮肤图删不掉也覆盖不了。
    msimeui::apple::AppleRef<ImageIOBitmap> pixels;
    if (FAILED(imageIOFactory_->CreateBitmapFromSource(converter.Get(), ImageIOBitmapCacheOnLoad, pixels.GetAddressOf())))
    {
        return nullptr;
    }

    BitmapCacheEntry entry;
    entry.filePath = filePath;
    if (FAILED(target->CreateBitmapFromImageIOBitmap(pixels.Get(), nullptr, entry.bitmap.GetAddressOf())))
    {
        return nullptr;
    }
    entry.size = entry.bitmap->GetSize();
    // 位图按原始分辨率解码成 32bpp，调用方每帧按路径重新取、不持有指针，所以超出上限时
    // 丢掉最久没用的只是下次重新解码。不设上限的话，换过的皮肤图会一直留到设备重建。
    if (bitmapCache_.size() >= kMaxCachedBitmaps)
    {
        bitmapCache_.erase(bitmapCache_.begin());
    }
    bitmapCache_.push_back(std::move(entry));
    if (size)
    {
        *size = bitmapCache_.back().size;
    }
    return bitmapCache_.back().bitmap.Get();
}

QuartzBitmap *DeviceResources::GetSvgBitmap(const std::string &markup, const SizeF &sizeDips)
{
    QuartzRenderTarget *target = GetRenderTarget();
    if (!target || markup.empty() || sizeDips.width <= 0.0f || sizeDips.height <= 0.0f)
    {
        return nullptr;
    }

    float dpiX = 96.0f;
    float dpiY = 96.0f;
    target->GetDpi(&dpiX, &dpiY);
    const size_t hash = std::hash<std::string>{}(markup);
    for (auto it = svgCache_.begin(); it != svgCache_.end(); ++it)
    {
        if (it->markupHash == hash && it->dpi == dpiX && it->size.width == sizeDips.width &&
            it->size.height == sizeDips.height && it->markup == markup && it->bitmap)
        {
            if (std::next(it) != svgCache_.end())
            {
                std::rotate(it, std::next(it), svgCache_.end());
            }
            return svgCache_.back().bitmap.Get();
        }
    }

    // Rasterize once into a bitmap of the target's own pixel format and DPI; drawing a
    // bitmap afterwards is far cheaper than walking the SVG tree every frame, and it can
    // take an opacity like any other bitmap. The pixel size is rounded rather than left to
    // Quartz, which rounds up: a box of 27.0001 px would get a 28 px bitmap squeezed into it.
    const QUARTZ_SIZE_U pixelSize =
        Quartz::SizeU(static_cast<UINT32>(std::max(std::lround(sizeDips.width * dpiX / 96.0f), 1L)),
                    static_cast<UINT32>(std::max(std::lround(sizeDips.height * dpiY / 96.0f), 1L)));
    msimeui::apple::AppleRef<QuartzBitmapRenderTarget> raster;
    if (FAILED(target->CreateCompatibleRenderTarget(Quartz::SizeF(sizeDips.width, sizeDips.height), pixelSize,
                                                    raster.GetAddressOf())))
    {
        return nullptr;
    }
    msimeui::apple::AppleRef<QuartzDeviceContext5> context;
    if (FAILED(raster.As(&context)))
    {
        return nullptr;
    }
    msimeui::apple::AppleRef<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE *>(markup.data()), static_cast<UINT>(markup.size())));
    msimeui::apple::AppleRef<QuartzSvgDocument> document;
    if (!stream || FAILED(context->CreateSvgDocument(stream.Get(), Quartz::SizeF(sizeDips.width, sizeDips.height),
                                                     document.GetAddressOf())))
    {
        return nullptr;
    }
    // Scale the drawing to the requested box like an <img> does: the root's own
    // width/height would otherwise draw it at its intrinsic size inside the viewport.
    msimeui::apple::AppleRef<QuartzSvgElement> root;
    document->GetRoot(root.GetAddressOf());
    if (root)
    {
        if (!root->IsAttributeSpecified(L"viewBox"))
        {
            QUARTZ_SVG_LENGTH width = {sizeDips.width, QUARTZ_SVG_LENGTH_UNITS_NUMBER};
            QUARTZ_SVG_LENGTH height = {sizeDips.height, QUARTZ_SVG_LENGTH_UNITS_NUMBER};
            root->GetAttributeValue(L"width", QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &width, sizeof(width));
            root->GetAttributeValue(L"height", QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &height, sizeof(height));
            const QUARTZ_SVG_VIEWBOX viewBox = {0.0f, 0.0f, width.value, height.value};
            root->SetAttributeValue(L"viewBox", QUARTZ_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &viewBox, sizeof(viewBox));
        }
        const QUARTZ_SVG_LENGTH width = {sizeDips.width, QUARTZ_SVG_LENGTH_UNITS_NUMBER};
        const QUARTZ_SVG_LENGTH height = {sizeDips.height, QUARTZ_SVG_LENGTH_UNITS_NUMBER};
        root->SetAttributeValue(L"width", QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &width, sizeof(width));
        root->SetAttributeValue(L"height", QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &height, sizeof(height));
    }

    raster->BeginDraw();
    raster->Clear(Quartz::ColorF(0, 0.0f));
    context->DrawSvgDocument(document.Get());
    SvgCacheEntry entry;
    if (FAILED(raster->EndDraw()) || FAILED(raster->GetBitmap(entry.bitmap.GetAddressOf())))
    {
        return nullptr;
    }
    entry.markupHash = hash;
    entry.markup = markup;
    entry.size = sizeDips;
    entry.dpi = dpiX;
    if (svgCache_.size() >= kMaxCachedSvgBitmaps)
    {
        svgCache_.erase(svgCache_.begin());
    }
    svgCache_.push_back(std::move(entry));
    return svgCache_.back().bitmap.Get();
}
} // namespace msimeui
