#pragma once

// Quartz 2D 绘图接口在 CoreGraphics 上的实现：对象类型。只给 ui/src/apple 的 quartz_*.cpp 用。
#include "apple_internal.h"

#include <memory>
#include <vector>

namespace msimeui::apple
{
using msimeui::apple::com::ComObject;

CGAffineTransform ToCG(const QUARTZ_MATRIX_3X2_F &m);
QUARTZ_MATRIX_3X2_F FromCG(const CGAffineTransform &t);
bool IsInfiniteRect(const QUARTZ_RECT_F &rect);

// ---- 资源基类：记住创建它的工厂（GetFactory） -----------------------------------------------
template <class... Interfaces>
class Resource : public ComObject<Interfaces...>
{
  public:
    explicit Resource(QuartzFactory *factory) : factory_(factory)
    {
        if (factory_)
        {
            factory_->AddRef();
        }
    }
    ~Resource() override
    {
        if (factory_)
        {
            factory_->Release();
        }
    }
    void STDMETHODCALLTYPE GetFactory(QuartzFactory **factory) const override
    {
        *factory = factory_;
        if (factory_)
        {
            factory_->AddRef();
        }
    }
    QuartzFactory *Factory() const
    {
        return factory_;
    }

  private:
    QuartzFactory *factory_ = nullptr;
};

// ---- 位图 ----------------------------------------------------------------------------------
// 像素一律是预乘的 BGRA（CoreGraphics 的 kCGImageAlphaPremultipliedFirst | ByteOrder32Little），
// 行宽 width * 4。目标位图在同一块内存上有一个 CGBitmapContext。
class CgBitmap final : public Resource<QuartzBitmap1>
{
  public:
    CgBitmap(QuartzFactory *factory, UINT32 width, UINT32 height, FLOAT dpiX, FLOAT dpiY, QUARTZ_PIXEL_FORMAT format,
             QUARTZ_BITMAP_OPTIONS options);
    ~CgBitmap() override;

    // QuartzBitmap
    QUARTZ_SIZE_F STDMETHODCALLTYPE GetSize() const override;
    QUARTZ_SIZE_U STDMETHODCALLTYPE GetPixelSize() const override;
    QUARTZ_PIXEL_FORMAT STDMETHODCALLTYPE GetPixelFormat() const override;
    void STDMETHODCALLTYPE GetDpi(FLOAT *dpiX, FLOAT *dpiY) const override;
    HRESULT STDMETHODCALLTYPE CopyFromBitmap(const QUARTZ_POINT_2U *destPoint, QuartzBitmap *bitmap,
                                             const QUARTZ_RECT_U *srcRect) override;
    HRESULT STDMETHODCALLTYPE CopyFromRenderTarget(const QUARTZ_POINT_2U *destPoint, QuartzRenderTarget *renderTarget,
                                                   const QUARTZ_RECT_U *srcRect) override;
    HRESULT STDMETHODCALLTYPE CopyFromMemory(const QUARTZ_RECT_U *dstRect, const void *srcData, UINT32 pitch) override;
    // QuartzBitmap1
    void STDMETHODCALLTYPE GetColorContext(QuartzColorContext **colorContext) const override;
    QUARTZ_BITMAP_OPTIONS STDMETHODCALLTYPE GetOptions() const override;
    HRESULT STDMETHODCALLTYPE Map(QUARTZ_MAP_OPTIONS options, QUARTZ_MAPPED_RECT *mappedRect) override;
    HRESULT STDMETHODCALLTYPE Unmap() override;

    UINT32 Width() const
    {
        return width_;
    }
    UINT32 Height() const
    {
        return height_;
    }
    FLOAT DpiX() const
    {
        return dpiX_;
    }
    FLOAT DpiY() const
    {
        return dpiY_;
    }
    BYTE *Pixels()
    {
        return pixels_->data();
    }
    const BYTE *Pixels() const
    {
        return pixels_->data();
    }
    size_t Stride() const
    {
        return static_cast<size_t>(width_) * 4;
    }
    // 写像素前调用：丢掉缓存的 CGImage，必要时复制像素（还有 CGImage 引用旧内存时）。
    void WillModify();
    // 画到这张位图上的上下文（只有 TARGET 位图有）。
    CGContextRef TargetContext();
    // 当前内容的 CGImage（+0，缓存到下一次修改）。
    CGImageRef Image();
    // 像素坐标裁出的子图（+0，小缓存）。
    CGImageRef CroppedImage(const CGRect &pixelRect);
    // 每次内容变化加一，效果缓存用它判断输入是否变了。
    uint64_t Generation() const
    {
        return generation_;
    }
    bool IsOpaqueFormat() const
    {
        return format_.alphaMode == QUARTZ_ALPHA_MODE_IGNORE;
    }

  private:
    void ReleaseImages();

    UINT32 width_;
    UINT32 height_;
    FLOAT dpiX_;
    FLOAT dpiY_;
    QUARTZ_PIXEL_FORMAT format_;
    QUARTZ_BITMAP_OPTIONS options_;
    std::shared_ptr<std::vector<BYTE>> pixels_;
    CGContextRef context_ = nullptr;
    CGImageRef image_ = nullptr;
    struct Crop
    {
        CGRect rect;
        CGImageRef image;
    };
    std::vector<Crop> crops_;
    uint64_t generation_ = 1;
};

CgBitmap *AsCgBitmap(QuartzImage *image);

// ---- 画刷 ----------------------------------------------------------------------------------
class CgSolidBrush final : public Resource<QuartzSolidColorBrush>
{
  public:
    CgSolidBrush(QuartzFactory *factory, const QUARTZ_COLOR_F &color, const QUARTZ_BRUSH_PROPERTIES *properties);
    void STDMETHODCALLTYPE SetOpacity(FLOAT opacity) override
    {
        opacity_ = opacity;
    }
    void STDMETHODCALLTYPE SetTransform(const QUARTZ_MATRIX_3X2_F *transform) override
    {
        transform_ = *transform;
    }
    FLOAT STDMETHODCALLTYPE GetOpacity() const override
    {
        return opacity_;
    }
    void STDMETHODCALLTYPE GetTransform(QUARTZ_MATRIX_3X2_F *transform) const override
    {
        *transform = transform_;
    }
    void STDMETHODCALLTYPE SetColor(const QUARTZ_COLOR_F *color) override
    {
        color_ = *color;
    }
    QUARTZ_COLOR_F STDMETHODCALLTYPE GetColor() const override
    {
        return color_;
    }
    using QuartzSolidColorBrush::SetColor;
    using QuartzBrush::SetTransform;

  private:
    QUARTZ_COLOR_F color_;
    FLOAT opacity_ = 1.0f;
    QUARTZ_MATRIX_3X2_F transform_;
};

// 位图画刷与图像画刷共用的绘制参数
struct PatternBrushState
{
    QuartzBitmap *bitmap = nullptr; // 不持有：由画刷对象持有
    bool hasSourceRect = false;
    QUARTZ_RECT_F sourceRect = {};
    QUARTZ_EXTEND_MODE extendX = QUARTZ_EXTEND_MODE_CLAMP;
    QUARTZ_EXTEND_MODE extendY = QUARTZ_EXTEND_MODE_CLAMP;
    CGInterpolationQuality interpolation = kCGInterpolationMedium;
    FLOAT opacity = 1.0f;
    QUARTZ_MATRIX_3X2_F transform;
};

class CgBitmapBrush final : public Resource<QuartzBitmapBrush>
{
  public:
    CgBitmapBrush(QuartzFactory *factory, QuartzBitmap *bitmap, const QUARTZ_BITMAP_BRUSH_PROPERTIES *bitmapProperties,
                  const QUARTZ_BRUSH_PROPERTIES *properties);
    ~CgBitmapBrush() override;
    void STDMETHODCALLTYPE SetOpacity(FLOAT opacity) override
    {
        opacity_ = opacity;
    }
    void STDMETHODCALLTYPE SetTransform(const QUARTZ_MATRIX_3X2_F *transform) override
    {
        transform_ = *transform;
    }
    FLOAT STDMETHODCALLTYPE GetOpacity() const override
    {
        return opacity_;
    }
    void STDMETHODCALLTYPE GetTransform(QUARTZ_MATRIX_3X2_F *transform) const override
    {
        *transform = transform_;
    }
    void STDMETHODCALLTYPE SetExtendModeX(QUARTZ_EXTEND_MODE mode) override
    {
        extendX_ = mode;
    }
    void STDMETHODCALLTYPE SetExtendModeY(QUARTZ_EXTEND_MODE mode) override
    {
        extendY_ = mode;
    }
    void STDMETHODCALLTYPE SetInterpolationMode(QUARTZ_BITMAP_INTERPOLATION_MODE mode) override
    {
        interpolation_ = mode;
    }
    void STDMETHODCALLTYPE SetBitmap(QuartzBitmap *bitmap) override;
    QUARTZ_EXTEND_MODE STDMETHODCALLTYPE GetExtendModeX() const override
    {
        return extendX_;
    }
    QUARTZ_EXTEND_MODE STDMETHODCALLTYPE GetExtendModeY() const override
    {
        return extendY_;
    }
    QUARTZ_BITMAP_INTERPOLATION_MODE STDMETHODCALLTYPE GetInterpolationMode() const override
    {
        return interpolation_;
    }
    void STDMETHODCALLTYPE GetBitmap(QuartzBitmap **bitmap) const override;
    using QuartzBrush::SetTransform;
    PatternBrushState State() const;

  private:
    QuartzBitmap *bitmap_ = nullptr;
    QUARTZ_EXTEND_MODE extendX_ = QUARTZ_EXTEND_MODE_CLAMP;
    QUARTZ_EXTEND_MODE extendY_ = QUARTZ_EXTEND_MODE_CLAMP;
    QUARTZ_BITMAP_INTERPOLATION_MODE interpolation_ = QUARTZ_BITMAP_INTERPOLATION_MODE_LINEAR;
    FLOAT opacity_ = 1.0f;
    QUARTZ_MATRIX_3X2_F transform_;
};

class CgImageBrush final : public Resource<QuartzImageBrush>
{
  public:
    CgImageBrush(QuartzFactory *factory, QuartzImage *image, const QUARTZ_IMAGE_BRUSH_PROPERTIES *imageProperties,
                 const QUARTZ_BRUSH_PROPERTIES *properties);
    ~CgImageBrush() override;
    void STDMETHODCALLTYPE SetOpacity(FLOAT opacity) override
    {
        opacity_ = opacity;
    }
    void STDMETHODCALLTYPE SetTransform(const QUARTZ_MATRIX_3X2_F *transform) override
    {
        transform_ = *transform;
    }
    FLOAT STDMETHODCALLTYPE GetOpacity() const override
    {
        return opacity_;
    }
    void STDMETHODCALLTYPE GetTransform(QUARTZ_MATRIX_3X2_F *transform) const override
    {
        *transform = transform_;
    }
    void STDMETHODCALLTYPE SetImage(QuartzImage *image) override;
    void STDMETHODCALLTYPE SetExtendModeX(QUARTZ_EXTEND_MODE mode) override
    {
        extendX_ = mode;
    }
    void STDMETHODCALLTYPE SetExtendModeY(QUARTZ_EXTEND_MODE mode) override
    {
        extendY_ = mode;
    }
    void STDMETHODCALLTYPE SetInterpolationMode(QUARTZ_INTERPOLATION_MODE mode) override
    {
        interpolation_ = mode;
    }
    void STDMETHODCALLTYPE SetSourceRectangle(const QUARTZ_RECT_F *rect) override
    {
        source_ = *rect;
    }
    void STDMETHODCALLTYPE GetImage(QuartzImage **image) const override;
    QUARTZ_EXTEND_MODE STDMETHODCALLTYPE GetExtendModeX() const override
    {
        return extendX_;
    }
    QUARTZ_EXTEND_MODE STDMETHODCALLTYPE GetExtendModeY() const override
    {
        return extendY_;
    }
    QUARTZ_INTERPOLATION_MODE STDMETHODCALLTYPE GetInterpolationMode() const override
    {
        return interpolation_;
    }
    void STDMETHODCALLTYPE GetSourceRectangle(QUARTZ_RECT_F *rect) const override
    {
        *rect = source_;
    }
    using QuartzBrush::SetTransform;
    PatternBrushState State() const;

  private:
    QuartzImage *image_ = nullptr;
    QUARTZ_RECT_F source_ = {};
    QUARTZ_EXTEND_MODE extendX_ = QUARTZ_EXTEND_MODE_CLAMP;
    QUARTZ_EXTEND_MODE extendY_ = QUARTZ_EXTEND_MODE_CLAMP;
    QUARTZ_INTERPOLATION_MODE interpolation_ = QUARTZ_INTERPOLATION_MODE_LINEAR;
    FLOAT opacity_ = 1.0f;
    QUARTZ_MATRIX_3X2_F transform_;
};

// ---- 笔触样式 ------------------------------------------------------------------------------
class CgStrokeStyle final : public Resource<QuartzStrokeStyle>
{
  public:
    CgStrokeStyle(QuartzFactory *factory, const QUARTZ_STROKE_STYLE_PROPERTIES &properties, const FLOAT *dashes,
                  UINT32 dashCount);
    QUARTZ_CAP_STYLE STDMETHODCALLTYPE GetStartCap() const override
    {
        return props_.startCap;
    }
    QUARTZ_CAP_STYLE STDMETHODCALLTYPE GetEndCap() const override
    {
        return props_.endCap;
    }
    QUARTZ_CAP_STYLE STDMETHODCALLTYPE GetDashCap() const override
    {
        return props_.dashCap;
    }
    FLOAT STDMETHODCALLTYPE GetMiterLimit() const override
    {
        return props_.miterLimit;
    }
    QUARTZ_LINE_JOIN STDMETHODCALLTYPE GetLineJoin() const override
    {
        return props_.lineJoin;
    }
    FLOAT STDMETHODCALLTYPE GetDashOffset() const override
    {
        return props_.dashOffset;
    }
    QUARTZ_DASH_STYLE STDMETHODCALLTYPE GetDashStyle() const override
    {
        return props_.dashStyle;
    }
    UINT32 STDMETHODCALLTYPE GetDashesCount() const override
    {
        return static_cast<UINT32>(dashes_.size());
    }
    void STDMETHODCALLTYPE GetDashes(FLOAT *dashes, UINT32 count) const override;

    // 设置 CGContext 的线帽、拼接、虚线（虚线长度按线宽缩放，和 Quartz 一致）。
    void Apply(CGContextRef context, FLOAT strokeWidth) const;

  private:
    QUARTZ_STROKE_STYLE_PROPERTIES props_;
    std::vector<FLOAT> dashes_;
};
// 没有笔触样式时 Quartz 的默认值：平头、斜接、斜接上限 10、实线。
void ApplyDefaultStroke(CGContextRef context);

// ---- 几何 ----------------------------------------------------------------------------------
class GeometryPaths
{
  public:
    virtual ~GeometryPaths() = default;
    // 填充用的路径（只含 FILLED 图形）
    virtual CGPathRef FillPath() const = 0;
    // 描边用的路径（所有图形）
    virtual CGPathRef StrokePath() const
    {
        return FillPath();
    }
    virtual bool EvenOdd() const
    {
        return false;
    }
};
GeometryPaths *AsGeometryPaths(QuartzGeometry *geometry);
// 把 CGPath 写进 Quartz 的 sink（CombineWithGeometry / Outline / Simplify 的输出）。
void StreamPathToSink(CGPathRef path, bool evenOdd, QuartzSimplifiedGeometrySink *sink);

HRESULT CreateRectangleGeometry(QuartzFactory *factory, const QUARTZ_RECT_F &rect, QuartzRectangleGeometry **out);
HRESULT CreateRoundedRectangleGeometry(QuartzFactory *factory, const QUARTZ_ROUNDED_RECT &rect,
                                       QuartzRoundedRectangleGeometry **out);
HRESULT CreateEllipseGeometry(QuartzFactory *factory, const QUARTZ_ELLIPSE &ellipse, QuartzEllipseGeometry **out);
HRESULT CreatePathGeometry(QuartzFactory *factory, QuartzPathGeometry **out);
// 圆角矩形路径：半径夹到边长一半（Quartz 的行为）。
CGPathRef CreateRoundedRectPath(const QUARTZ_ROUNDED_RECT &rect, const CGAffineTransform *transform);

// ---- 渲染目标 ------------------------------------------------------------------------------
HRESULT CreateWindowRenderTarget(QuartzFactory *factory, const QUARTZ_RENDER_TARGET_PROPERTIES *properties,
                                 const QUARTZ_HWND_RENDER_TARGET_PROPERTIES *hwndProperties,
                                 QuartzHwndRenderTarget **out);
HRESULT CreateGaussianBlurEffect(QuartzEffect **out);
// DrawImage 用：效果输出的图像（模糊后的 CGImage 以及它相对 DrawImage 偏移的 DIP 原点）。
bool RenderEffectImage(QuartzImage *image, CGImageRef *result, QUARTZ_POINT_2F *originDips, QUARTZ_SIZE_F *sizeDips);
} // namespace msimeui::apple
