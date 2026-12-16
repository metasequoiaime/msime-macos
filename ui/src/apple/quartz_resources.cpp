// Quartz 资源：位图、画刷、笔触样式。
#include "quartz_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace msimeui::apple
{
CGColorSpaceRef SrgbColorSpace()
{
    static CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    return space;
}

CGAffineTransform ToCG(const QUARTZ_MATRIX_3X2_F &m)
{
    return CGAffineTransformMake(m._11, m._12, m._21, m._22, m._31, m._32);
}

QUARTZ_MATRIX_3X2_F FromCG(const CGAffineTransform &t)
{
    QUARTZ_MATRIX_3X2_F m;
    m._11 = static_cast<FLOAT>(t.a);
    m._12 = static_cast<FLOAT>(t.b);
    m._21 = static_cast<FLOAT>(t.c);
    m._22 = static_cast<FLOAT>(t.d);
    m._31 = static_cast<FLOAT>(t.tx);
    m._32 = static_cast<FLOAT>(t.ty);
    return m;
}

bool IsInfiniteRect(const QUARTZ_RECT_F &rect)
{
    return rect.left <= -1e30f && rect.top <= -1e30f && rect.right >= 1e30f && rect.bottom >= 1e30f;
}

bool BrushSolidColor(IUnknown *brushOrEffect, QUARTZ_COLOR_F *color)
{
    if (!brushOrEffect)
    {
        return false;
    }
    if (auto *solid = dynamic_cast<CgSolidBrush *>(brushOrEffect))
    {
        *color = solid->GetColor();
        color->a *= solid->GetOpacity();
        return true;
    }
    QuartzSolidColorBrush *brush = nullptr;
    if (SUCCEEDED(brushOrEffect->QueryInterface(__uuidof(QuartzSolidColorBrush), reinterpret_cast<void **>(&brush))) &&
        brush)
    {
        *color = brush->GetColor();
        color->a *= brush->GetOpacity();
        brush->Release();
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// CgBitmap
// ---------------------------------------------------------------------------------------------
namespace
{
constexpr CGBitmapInfo kPremultipliedBgra =
    static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little;
constexpr CGBitmapInfo kOpaqueBgra = static_cast<CGBitmapInfo>(kCGImageAlphaNoneSkipFirst) | kCGBitmapByteOrder32Little;

void ReleaseProviderBuffer(void *info, const void *, size_t)
{
    delete static_cast<std::shared_ptr<std::vector<BYTE>> *>(info);
}
} // namespace

CgBitmap::CgBitmap(QuartzFactory *factory, UINT32 width, UINT32 height, FLOAT dpiX, FLOAT dpiY,
                   QUARTZ_PIXEL_FORMAT format, QUARTZ_BITMAP_OPTIONS options)
    : Resource(factory), width_(std::max(width, 1u)), height_(std::max(height, 1u)), dpiX_(dpiX > 0 ? dpiX : 96.0f),
      dpiY_(dpiY > 0 ? dpiY : 96.0f), format_(format), options_(options),
      pixels_(std::make_shared<std::vector<BYTE>>(static_cast<size_t>(width_) * height_ * 4, 0))
{
    if (format_.format == QUARTZ_FORMAT_UNKNOWN)
    {
        format_.format = QUARTZ_FORMAT_B8G8R8A8_UNORM;
    }
    if (format_.alphaMode == QUARTZ_ALPHA_MODE_UNKNOWN)
    {
        format_.alphaMode = QUARTZ_ALPHA_MODE_PREMULTIPLIED;
    }
}

CgBitmap::~CgBitmap()
{
    ReleaseImages();
    if (context_)
    {
        CGContextRelease(context_);
    }
}

void CgBitmap::ReleaseImages()
{
    if (image_)
    {
        CGImageRelease(image_);
        image_ = nullptr;
    }
    for (Crop &crop : crops_)
    {
        CGImageRelease(crop.image);
    }
    crops_.clear();
}

void CgBitmap::WillModify()
{
    const bool hadImage = image_ != nullptr || !crops_.empty();
    ReleaseImages();
    ++generation_;
    // 不是目标位图时 CGImage 直接引用这块内存；还有别人（正在提交的绘制）持有它时换一块新的。
    if (hadImage && !context_ && pixels_.use_count() > 1)
    {
        pixels_ = std::make_shared<std::vector<BYTE>>(*pixels_);
    }
}

CGContextRef CgBitmap::TargetContext()
{
    if (!context_)
    {
        ReleaseImages();
        if (pixels_.use_count() > 1)
        {
            pixels_ = std::make_shared<std::vector<BYTE>>(*pixels_);
        }
        context_ = CGBitmapContextCreate(pixels_->data(), width_, height_, 8, Stride(), SrgbColorSpace(),
                                         IsOpaqueFormat() ? kOpaqueBgra : kPremultipliedBgra);
    }
    return context_;
}

CGImageRef CgBitmap::Image()
{
    if (image_)
    {
        return image_;
    }
    if (context_)
    {
        // 目标位图：写时复制的快照，之后的绘制不会改到它。
        image_ = CGBitmapContextCreateImage(context_);
        return image_;
    }
    auto *owner = new std::shared_ptr<std::vector<BYTE>>(pixels_);
    CGDataProviderRef provider =
        CGDataProviderCreateWithData(owner, pixels_->data(), pixels_->size(), &ReleaseProviderBuffer);
    image_ = CGImageCreate(width_, height_, 8, 32, Stride(), SrgbColorSpace(),
                           IsOpaqueFormat() ? kOpaqueBgra : kPremultipliedBgra, provider, nullptr, false,
                           kCGRenderingIntentDefault);
    CGDataProviderRelease(provider);
    return image_;
}

CGImageRef CgBitmap::CroppedImage(const CGRect &pixelRect)
{
    const CGRect full = CGRectMake(0, 0, width_, height_);
    const CGRect rect = CGRectIntersection(CGRectIntegral(pixelRect), full);
    if (CGRectIsEmpty(rect))
    {
        return nullptr;
    }
    if (CGRectEqualToRect(rect, full))
    {
        return Image();
    }
    for (auto it = crops_.begin(); it != crops_.end(); ++it)
    {
        if (CGRectEqualToRect(it->rect, rect))
        {
            return it->image;
        }
    }
    CGImageRef base = Image();
    if (!base)
    {
        return nullptr;
    }
    CGImageRef cropped = CGImageCreateWithImageInRect(base, rect);
    if (!cropped)
    {
        return nullptr;
    }
    constexpr size_t kMaxCrops = 24;
    if (crops_.size() >= kMaxCrops)
    {
        CGImageRelease(crops_.front().image);
        crops_.erase(crops_.begin());
    }
    crops_.push_back({rect, cropped});
    return cropped;
}

QUARTZ_SIZE_F CgBitmap::GetSize() const
{
    return {static_cast<FLOAT>(width_) * 96.0f / dpiX_, static_cast<FLOAT>(height_) * 96.0f / dpiY_};
}

QUARTZ_SIZE_U CgBitmap::GetPixelSize() const
{
    return {width_, height_};
}

QUARTZ_PIXEL_FORMAT CgBitmap::GetPixelFormat() const
{
    return format_;
}

void CgBitmap::GetDpi(FLOAT *dpiX, FLOAT *dpiY) const
{
    if (dpiX)
        *dpiX = dpiX_;
    if (dpiY)
        *dpiY = dpiY_;
}

HRESULT CgBitmap::CopyFromBitmap(const QUARTZ_POINT_2U *destPoint, QuartzBitmap *bitmap, const QUARTZ_RECT_U *srcRect)
{
    CgBitmap *source = AsCgBitmap(bitmap);
    if (!source)
    {
        return E_INVALIDARG;
    }
    if (source == this)
    {
        return E_INVALIDARG;
    }
    QUARTZ_RECT_U src = srcRect ? *srcRect : QUARTZ_RECT_U{0, 0, source->width_, source->height_};
    src.right = std::min(src.right, source->width_);
    src.bottom = std::min(src.bottom, source->height_);
    const UINT32 dx = destPoint ? destPoint->x : 0;
    const UINT32 dy = destPoint ? destPoint->y : 0;
    if (src.right <= src.left || src.bottom <= src.top || dx >= width_ || dy >= height_)
    {
        return S_OK;
    }
    // 源是目标位图时它的绘制都已经直接写进了像素。
    if (source->context_)
    {
        CGContextFlush(source->context_);
    }
    WillModify();
    const UINT32 w = std::min(src.right - src.left, width_ - dx);
    const UINT32 h = std::min(src.bottom - src.top, height_ - dy);
    for (UINT32 row = 0; row < h; ++row)
    {
        std::memcpy(Pixels() + (static_cast<size_t>(dy + row) * width_ + dx) * 4,
                    source->Pixels() + (static_cast<size_t>(src.top + row) * source->width_ + src.left) * 4,
                    static_cast<size_t>(w) * 4);
    }
    return S_OK;
}

HRESULT CgBitmap::CopyFromRenderTarget(const QUARTZ_POINT_2U *destPoint, QuartzRenderTarget *renderTarget,
                                       const QUARTZ_RECT_U *srcRect)
{
    QuartzDeviceContext *context = nullptr;
    if (!renderTarget ||
        FAILED(renderTarget->QueryInterface(__uuidof(QuartzDeviceContext), reinterpret_cast<void **>(&context))))
    {
        return E_INVALIDARG;
    }
    QuartzImage *target = nullptr;
    context->GetTarget(&target);
    context->Release();
    CgBitmap *bitmap = AsCgBitmap(target);
    const HRESULT hr = bitmap ? CopyFromBitmap(destPoint, bitmap, srcRect) : E_NOTIMPL;
    if (target)
    {
        target->Release();
    }
    return hr;
}

HRESULT CgBitmap::CopyFromMemory(const QUARTZ_RECT_U *dstRect, const void *srcData, UINT32 pitch)
{
    if (!srcData)
    {
        return E_INVALIDARG;
    }
    QUARTZ_RECT_U dst = dstRect ? *dstRect : QUARTZ_RECT_U{0, 0, width_, height_};
    dst.right = std::min(dst.right, width_);
    dst.bottom = std::min(dst.bottom, height_);
    if (dst.right <= dst.left || dst.bottom <= dst.top)
    {
        return S_OK;
    }
    WillModify();
    const auto *bytes = static_cast<const BYTE *>(srcData);
    for (UINT32 row = dst.top; row < dst.bottom; ++row)
    {
        std::memcpy(Pixels() + (static_cast<size_t>(row) * width_ + dst.left) * 4,
                    bytes + static_cast<size_t>(row - dst.top) * pitch, static_cast<size_t>(dst.right - dst.left) * 4);
    }
    return S_OK;
}

void CgBitmap::GetColorContext(QuartzColorContext **colorContext) const
{
    *colorContext = nullptr;
}

QUARTZ_BITMAP_OPTIONS CgBitmap::GetOptions() const
{
    return options_;
}

HRESULT CgBitmap::Map(QUARTZ_MAP_OPTIONS options, QUARTZ_MAPPED_RECT *mappedRect)
{
    if (!mappedRect)
    {
        return E_POINTER;
    }
    if (context_)
    {
        CGContextFlush(context_);
    }
    if (options & (QUARTZ_MAP_OPTIONS_WRITE | QUARTZ_MAP_OPTIONS_DISCARD))
    {
        WillModify();
    }
    mappedRect->pitch = static_cast<UINT32>(Stride());
    mappedRect->bits = Pixels();
    return S_OK;
}

HRESULT CgBitmap::Unmap()
{
    return S_OK;
}

CgBitmap *AsCgBitmap(QuartzImage *image)
{
    return image ? dynamic_cast<CgBitmap *>(image) : nullptr;
}

CGImageRef BitmapCGImage(QuartzBitmap *bitmap)
{
    CgBitmap *cg = AsCgBitmap(bitmap);
    return cg ? cg->Image() : nullptr;
}

// ---------------------------------------------------------------------------------------------
// 画刷
// ---------------------------------------------------------------------------------------------
namespace
{
CGInterpolationQuality ToQuality(QUARTZ_INTERPOLATION_MODE mode)
{
    switch (mode)
    {
    case QUARTZ_INTERPOLATION_MODE_NEAREST_NEIGHBOR:
        return kCGInterpolationNone;
    case QUARTZ_INTERPOLATION_MODE_LINEAR:
        return kCGInterpolationLow;
    case QUARTZ_INTERPOLATION_MODE_CUBIC:
    case QUARTZ_INTERPOLATION_MODE_MULTI_SAMPLE_LINEAR:
    case QUARTZ_INTERPOLATION_MODE_ANISOTROPIC:
        return kCGInterpolationMedium;
    case QUARTZ_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC:
        return kCGInterpolationHigh;
    }
    return kCGInterpolationLow;
}
} // namespace

CgSolidBrush::CgSolidBrush(QuartzFactory *factory, const QUARTZ_COLOR_F &color, const QUARTZ_BRUSH_PROPERTIES *properties)
    : Resource(factory), color_(color), transform_(Quartz::IdentityMatrix())
{
    if (properties)
    {
        opacity_ = properties->opacity;
        transform_ = properties->transform;
    }
}

CgBitmapBrush::CgBitmapBrush(QuartzFactory *factory, QuartzBitmap *bitmap,
                             const QUARTZ_BITMAP_BRUSH_PROPERTIES *bitmapProperties,
                             const QUARTZ_BRUSH_PROPERTIES *properties)
    : Resource(factory), transform_(Quartz::IdentityMatrix())
{
    SetBitmap(bitmap);
    if (bitmapProperties)
    {
        extendX_ = bitmapProperties->extendModeX;
        extendY_ = bitmapProperties->extendModeY;
        interpolation_ = bitmapProperties->interpolationMode;
    }
    if (properties)
    {
        opacity_ = properties->opacity;
        transform_ = properties->transform;
    }
}

CgBitmapBrush::~CgBitmapBrush()
{
    if (bitmap_)
    {
        bitmap_->Release();
    }
}

void CgBitmapBrush::SetBitmap(QuartzBitmap *bitmap)
{
    if (bitmap)
    {
        bitmap->AddRef();
    }
    if (bitmap_)
    {
        bitmap_->Release();
    }
    bitmap_ = bitmap;
}

void CgBitmapBrush::GetBitmap(QuartzBitmap **bitmap) const
{
    *bitmap = bitmap_;
    if (bitmap_)
    {
        bitmap_->AddRef();
    }
}

PatternBrushState CgBitmapBrush::State() const
{
    PatternBrushState state;
    state.bitmap = bitmap_;
    state.extendX = extendX_;
    state.extendY = extendY_;
    state.interpolation = interpolation_ == QUARTZ_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR ? kCGInterpolationNone
                                                                                          : kCGInterpolationLow;
    state.opacity = opacity_;
    state.transform = transform_;
    return state;
}

CgImageBrush::CgImageBrush(QuartzFactory *factory, QuartzImage *image,
                           const QUARTZ_IMAGE_BRUSH_PROPERTIES *imageProperties, const QUARTZ_BRUSH_PROPERTIES *properties)
    : Resource(factory), transform_(Quartz::IdentityMatrix())
{
    SetImage(image);
    if (imageProperties)
    {
        source_ = imageProperties->sourceRectangle;
        extendX_ = imageProperties->extendModeX;
        extendY_ = imageProperties->extendModeY;
        interpolation_ = imageProperties->interpolationMode;
    }
    if (properties)
    {
        opacity_ = properties->opacity;
        transform_ = properties->transform;
    }
}

CgImageBrush::~CgImageBrush()
{
    if (image_)
    {
        image_->Release();
    }
}

void CgImageBrush::SetImage(QuartzImage *image)
{
    if (image)
    {
        image->AddRef();
    }
    if (image_)
    {
        image_->Release();
    }
    image_ = image;
}

void CgImageBrush::GetImage(QuartzImage **image) const
{
    *image = image_;
    if (image_)
    {
        image_->AddRef();
    }
}

PatternBrushState CgImageBrush::State() const
{
    PatternBrushState state;
    state.bitmap = AsCgBitmap(image_);
    state.hasSourceRect = true;
    state.sourceRect = source_;
    state.extendX = extendX_;
    state.extendY = extendY_;
    state.interpolation = ToQuality(interpolation_);
    state.opacity = opacity_;
    state.transform = transform_;
    return state;
}

// ---------------------------------------------------------------------------------------------
// 笔触样式
// ---------------------------------------------------------------------------------------------
namespace
{
CGLineCap ToCap(QUARTZ_CAP_STYLE cap)
{
    switch (cap)
    {
    case QUARTZ_CAP_STYLE_FLAT:
        return kCGLineCapButt;
    case QUARTZ_CAP_STYLE_SQUARE:
        return kCGLineCapSquare;
    case QUARTZ_CAP_STYLE_ROUND:
    case QUARTZ_CAP_STYLE_TRIANGLE:
        return kCGLineCapRound;
    }
    return kCGLineCapButt;
}
} // namespace

CgStrokeStyle::CgStrokeStyle(QuartzFactory *factory, const QUARTZ_STROKE_STYLE_PROPERTIES &properties,
                             const FLOAT *dashes, UINT32 dashCount)
    : Resource(factory), props_(properties)
{
    if (dashes && dashCount > 0)
    {
        dashes_.assign(dashes, dashes + dashCount);
    }
}

void CgStrokeStyle::GetDashes(FLOAT *dashes, UINT32 count) const
{
    for (UINT32 i = 0; i < count && i < dashes_.size(); ++i)
    {
        dashes[i] = dashes_[i];
    }
}

void CgStrokeStyle::Apply(CGContextRef context, FLOAT strokeWidth) const
{
    std::vector<CGFloat> pattern;
    switch (props_.dashStyle)
    {
    case QUARTZ_DASH_STYLE_SOLID:
        break;
    case QUARTZ_DASH_STYLE_DASH:
        pattern = {2, 2};
        break;
    case QUARTZ_DASH_STYLE_DOT:
        pattern = {0, 2};
        break;
    case QUARTZ_DASH_STYLE_DASH_DOT:
        pattern = {2, 2, 0, 2};
        break;
    case QUARTZ_DASH_STYLE_DASH_DOT_DOT:
        pattern = {2, 2, 0, 2, 0, 2};
        break;
    case QUARTZ_DASH_STYLE_CUSTOM:
        pattern.assign(dashes_.begin(), dashes_.end());
        break;
    }
    const bool dashed = !pattern.empty();
    CGContextSetLineCap(context, ToCap(dashed ? props_.dashCap : props_.startCap));
    switch (props_.lineJoin)
    {
    case QUARTZ_LINE_JOIN_MITER:
    case QUARTZ_LINE_JOIN_MITER_OR_BEVEL:
        CGContextSetLineJoin(context, kCGLineJoinMiter);
        break;
    case QUARTZ_LINE_JOIN_BEVEL:
        CGContextSetLineJoin(context, kCGLineJoinBevel);
        break;
    case QUARTZ_LINE_JOIN_ROUND:
        CGContextSetLineJoin(context, kCGLineJoinRound);
        break;
    }
    CGContextSetMiterLimit(context, std::max(props_.miterLimit, 1.0f));
    if (dashed)
    {
        const CGFloat width = std::max(strokeWidth, 0.0001f);
        for (CGFloat &value : pattern)
        {
            // CoreGraphics 不画长度为 0 的段；点线用极短的段配合圆/方线帽。
            value = std::max(value * width, static_cast<CGFloat>(0.001));
        }
        CGContextSetLineDash(context, props_.dashOffset * width, pattern.data(), pattern.size());
    }
    else
    {
        CGContextSetLineDash(context, 0, nullptr, 0);
    }
}

void ApplyDefaultStroke(CGContextRef context)
{
    CGContextSetLineCap(context, kCGLineCapButt);
    CGContextSetLineJoin(context, kCGLineJoinMiter);
    CGContextSetMiterLimit(context, 10.0);
    CGContextSetLineDash(context, 0, nullptr, 0);
}
} // namespace msimeui::apple
