// Quartz 渲染目标在 CGContext 上的实现。一个类同时充当 QuartzDeviceContext5（窗口目标 / 设备上下文）、
// QuartzBitmapRenderTarget（CreateCompatibleRenderTarget）和 QuartzHwndRenderTarget。
//
// 坐标：BeginDraw 时记下“基准 CTM”——把 DIP（左上原点、Y 向下）映射到设备像素；每次绘制前把
// CGContext 的 CTM 调成 基准 × Quartz 变换。裁剪和图层用 CGContextSaveGState / RestoreGState 实现，
// 恢复后 CTM 会回到入栈时的值，所以绘制前总是按当前 Quartz 变换重新对齐。
#include "quartz_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace msimeui::apple
{
namespace
{
// 窗口目标默认画到窗口自己的“后台缓冲”，GetTarget 返回这个占位图像。
class WindowSurfaceImage final : public Resource<QuartzImage>
{
  public:
    using Resource::Resource;
};

class StubDevice final : public Resource<QuartzDevice>
{
  public:
    using Resource::Resource;
};

class CgLayer final : public Resource<QuartzLayer>
{
  public:
    CgLayer(QuartzFactory *factory, QUARTZ_SIZE_F size) : Resource(factory), size_(size)
    {
    }
    QUARTZ_SIZE_F STDMETHODCALLTYPE GetSize() const override
    {
        return size_;
    }

  private:
    QUARTZ_SIZE_F size_;
};

bool SameTransform(const CGAffineTransform &a, const CGAffineTransform &b)
{
    return std::fabs(a.a - b.a) < 1e-9 && std::fabs(a.b - b.b) < 1e-9 && std::fabs(a.c - b.c) < 1e-9 &&
           std::fabs(a.d - b.d) < 1e-9 && std::fabs(a.tx - b.tx) < 1e-7 && std::fabs(a.ty - b.ty) < 1e-7;
}

CGRect ToCGRect(const QUARTZ_RECT_F &r)
{
    return CGRectMake(r.left, r.top, r.right - r.left, r.bottom - r.top);
}

void SetFill(CGContextRef context, const QUARTZ_COLOR_F &color, FLOAT opacity)
{
    const CGFloat components[4] = {color.r, color.g, color.b, color.a * opacity};
    CGContextSetFillColorSpace(context, SrgbColorSpace());
    CGContextSetFillColor(context, components);
}

void SetStroke(CGContextRef context, const QUARTZ_COLOR_F &color, FLOAT opacity)
{
    const CGFloat components[4] = {color.r, color.g, color.b, color.a * opacity};
    CGContextSetStrokeColorSpace(context, SrgbColorSpace());
    CGContextSetStrokeColor(context, components);
}

// 在 Y 向下的坐标里画 CGImage：dest 是 DIP 矩形。
void DrawImageFlipped(CGContextRef context, CGImageRef image, const CGRect &dest)
{
    CGContextSaveGState(context);
    CGContextTranslateCTM(context, dest.origin.x, dest.origin.y + dest.size.height);
    CGContextScaleCTM(context, 1.0, -1.0);
    CGContextDrawImage(context, CGRectMake(0, 0, dest.size.width, dest.size.height), image);
    CGContextRestoreGState(context);
}

CGBlendMode ToBlend(QUARTZ_COMPOSITE_MODE mode)
{
    switch (mode)
    {
    case QUARTZ_COMPOSITE_MODE_SOURCE_OVER:
        return kCGBlendModeNormal;
    case QUARTZ_COMPOSITE_MODE_DESTINATION_OVER:
        return kCGBlendModeDestinationOver;
    case QUARTZ_COMPOSITE_MODE_SOURCE_IN:
        return kCGBlendModeSourceIn;
    case QUARTZ_COMPOSITE_MODE_DESTINATION_IN:
        return kCGBlendModeDestinationIn;
    case QUARTZ_COMPOSITE_MODE_SOURCE_OUT:
        return kCGBlendModeSourceOut;
    case QUARTZ_COMPOSITE_MODE_DESTINATION_OUT:
        return kCGBlendModeDestinationOut;
    case QUARTZ_COMPOSITE_MODE_SOURCE_ATOP:
        return kCGBlendModeSourceAtop;
    case QUARTZ_COMPOSITE_MODE_DESTINATION_ATOP:
        return kCGBlendModeDestinationAtop;
    case QUARTZ_COMPOSITE_MODE_XOR:
        return kCGBlendModeXOR;
    case QUARTZ_COMPOSITE_MODE_PLUS:
        return kCGBlendModePlusLighter;
    case QUARTZ_COMPOSITE_MODE_SOURCE_COPY:
    case QUARTZ_COMPOSITE_MODE_BOUNDED_SOURCE_COPY:
        return kCGBlendModeCopy;
    case QUARTZ_COMPOSITE_MODE_MASK_INVERT:
        return kCGBlendModeDifference;
    }
    return kCGBlendModeNormal;
}
} // namespace

class CgRenderTarget final
    : public Resource<QuartzDeviceContext5, QuartzBitmapRenderTarget, QuartzHwndRenderTarget>
{
  public:
    enum class Kind
    {
        Window,
        Bitmap,
    };

    CgRenderTarget(QuartzFactory *factory, Kind kind) : Resource(factory), kind_(kind)
    {
        transform_ = Quartz::IdentityMatrix();
        if (kind_ == Kind::Window)
        {
            windowImage_ = new WindowSurfaceImage(factory);
            target_ = windowImage_;
            target_->AddRef();
        }
    }
    ~CgRenderTarget() override
    {
        if (drawing_)
        {
            EndDraw(nullptr, nullptr);
        }
        if (target_)
            target_->Release();
        if (windowImage_)
            windowImage_->Release();
        if (device_)
            device_->Release();
    }

    void InitWindow(HWND hwnd, FLOAT dpi)
    {
        hwnd_ = hwnd;
        HostSurface surface;
        const double scale = GetHostSurface(hwnd, &surface) ? surface.backingScale : 1.0;
        dpiX_ = dpiY_ = dpi > 0.0f ? dpi : static_cast<FLOAT>(96.0 * scale);
    }
    void InitBitmap(CgBitmap *bitmap)
    {
        SetTarget(bitmap);
        bitmap->GetDpi(&dpiX_, &dpiY_);
    }

    // ---- QuartzRenderTarget ---------------------------------------------------------------
    HRESULT STDMETHODCALLTYPE CreateBitmap(QUARTZ_SIZE_U size, const void *srcData, UINT32 pitch,
                                           const QUARTZ_BITMAP_PROPERTIES *properties, QuartzBitmap **bitmap) override
    {
        const QUARTZ_PIXEL_FORMAT format = properties ? properties->pixelFormat : Quartz::PixelFormat();
        const FLOAT dpiX = properties && properties->dpiX > 0 ? properties->dpiX : 96.0f;
        const FLOAT dpiY = properties && properties->dpiY > 0 ? properties->dpiY : 96.0f;
        auto *created = new CgBitmap(Factory(), size.width, size.height, dpiX, dpiY, format, QUARTZ_BITMAP_OPTIONS_NONE);
        if (srcData)
        {
            created->CopyFromMemory(nullptr, srcData, pitch);
        }
        return msimeui::apple::com::Hand<QuartzBitmap>(created, bitmap);
    }
    HRESULT STDMETHODCALLTYPE CreateBitmapFromImageIOBitmap(ImageIOBitmapSource *source,
                                                        const QUARTZ_BITMAP_PROPERTIES *properties,
                                                        QuartzBitmap **bitmap) override
    {
        QuartzBitmap1 *created = nullptr;
        QUARTZ_BITMAP_PROPERTIES1 props1 = Quartz::BitmapProperties1();
        if (properties)
        {
            props1.pixelFormat = properties->pixelFormat;
            props1.dpiX = properties->dpiX;
            props1.dpiY = properties->dpiY;
        }
        const HRESULT hr = CreateBitmapFromWicImpl(source, props1, &created);
        *bitmap = created;
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateSharedBitmap(REFIID, void *data, const QUARTZ_BITMAP_PROPERTIES *properties,
                                                 QuartzBitmap **bitmap) override
    {
        // 只支持共享 compat 自己的位图（同一个“设备”上就是同一个对象）。
        CgBitmap *source = AsCgBitmap(static_cast<QuartzBitmap *>(static_cast<IUnknown *>(data)));
        (void)properties;
        if (!source)
        {
            *bitmap = nullptr;
            return E_NOTIMPL;
        }
        source->AddRef();
        *bitmap = source;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateBitmapBrush(QuartzBitmap *bitmap, const QUARTZ_BITMAP_BRUSH_PROPERTIES *bitmapProps,
                                                const QUARTZ_BRUSH_PROPERTIES *brushProps,
                                                QuartzBitmapBrush **brush) override
    {
        return msimeui::apple::com::Hand<QuartzBitmapBrush>(new CgBitmapBrush(Factory(), bitmap, bitmapProps, brushProps), brush);
    }
    HRESULT STDMETHODCALLTYPE CreateSolidColorBrush(const QUARTZ_COLOR_F *color, const QUARTZ_BRUSH_PROPERTIES *props,
                                                    QuartzSolidColorBrush **brush) override
    {
        if (!color)
        {
            return E_INVALIDARG;
        }
        return msimeui::apple::com::Hand<QuartzSolidColorBrush>(new CgSolidBrush(Factory(), *color, props), brush);
    }
    HRESULT STDMETHODCALLTYPE CreateCompatibleRenderTarget(const QUARTZ_SIZE_F *desiredSize,
                                                           const QUARTZ_SIZE_U *desiredPixelSize,
                                                           const QUARTZ_PIXEL_FORMAT *desiredFormat,
                                                           QUARTZ_COMPATIBLE_RENDER_TARGET_OPTIONS,
                                                           QuartzBitmapRenderTarget **out) override
    {
        FLOAT dpiX = dpiX_;
        FLOAT dpiY = dpiY_;
        QUARTZ_SIZE_U pixels = {};
        if (desiredPixelSize)
        {
            pixels = *desiredPixelSize;
            if (desiredSize && desiredSize->width > 0 && desiredSize->height > 0)
            {
                dpiX = pixels.width * 96.0f / desiredSize->width;
                dpiY = pixels.height * 96.0f / desiredSize->height;
            }
        }
        else
        {
            const QUARTZ_SIZE_F size = desiredSize ? *desiredSize : GetSize();
            pixels.width = static_cast<UINT32>(std::max(std::ceil(size.width * dpiX / 96.0f - 0.001f), 1.0f));
            pixels.height = static_cast<UINT32>(std::max(std::ceil(size.height * dpiY / 96.0f - 0.001f), 1.0f));
        }
        QUARTZ_PIXEL_FORMAT format = desiredFormat ? *desiredFormat : Quartz::PixelFormat();
        auto *bitmap = new CgBitmap(Factory(), pixels.width, pixels.height, dpiX, dpiY, format,
                                    QUARTZ_BITMAP_OPTIONS_TARGET);
        auto *target = new CgRenderTarget(Factory(), Kind::Bitmap);
        target->InitBitmap(bitmap);
        QuartzDevice *device = nullptr;
        GetDevice(&device);
        target->device_ = device;
        target->textAntialias_ = textAntialias_;
        bitmap->Release();
        return msimeui::apple::com::Hand<QuartzBitmapRenderTarget>(target, out);
    }
    HRESULT STDMETHODCALLTYPE CreateLayer(const QUARTZ_SIZE_F *size, QuartzLayer **layer) override
    {
        return msimeui::apple::com::Hand<QuartzLayer>(new CgLayer(Factory(), size ? *size : QUARTZ_SIZE_F{0, 0}), layer);
    }

    void STDMETHODCALLTYPE DrawLine(QUARTZ_POINT_2F p0, QUARTZ_POINT_2F p1, QuartzBrush *brush, FLOAT strokeWidth,
                                    QuartzStrokeStyle *strokeStyle) override
    {
        if (!Prepare())
            return;
        CGContextBeginPath(ctx_);
        CGContextMoveToPoint(ctx_, p0.x, p0.y);
        CGContextAddLineToPoint(ctx_, p1.x, p1.y);
        StrokeCurrentPath(brush, strokeWidth, strokeStyle);
    }
    void STDMETHODCALLTYPE DrawRectangle(const QUARTZ_RECT_F *rect, QuartzBrush *brush, FLOAT strokeWidth,
                                         QuartzStrokeStyle *strokeStyle) override
    {
        if (!rect || !Prepare())
            return;
        CGContextBeginPath(ctx_);
        CGContextAddRect(ctx_, ToCGRect(*rect));
        StrokeCurrentPath(brush, strokeWidth, strokeStyle);
    }
    void STDMETHODCALLTYPE FillRectangle(const QUARTZ_RECT_F *rect, QuartzBrush *brush) override
    {
        if (!rect || !Prepare())
            return;
        CGContextBeginPath(ctx_);
        CGContextAddRect(ctx_, ToCGRect(*rect));
        FillCurrentPath(brush, false);
    }
    void STDMETHODCALLTYPE DrawRoundedRectangle(const QUARTZ_ROUNDED_RECT *roundedRect, QuartzBrush *brush,
                                                FLOAT strokeWidth, QuartzStrokeStyle *strokeStyle) override
    {
        if (!roundedRect || !Prepare())
            return;
        CGPathRef path = CreateRoundedRectPath(*roundedRect, nullptr);
        CGContextBeginPath(ctx_);
        CGContextAddPath(ctx_, path);
        CGPathRelease(path);
        StrokeCurrentPath(brush, strokeWidth, strokeStyle);
    }
    void STDMETHODCALLTYPE FillRoundedRectangle(const QUARTZ_ROUNDED_RECT *roundedRect, QuartzBrush *brush) override
    {
        if (!roundedRect || !Prepare())
            return;
        CGPathRef path = CreateRoundedRectPath(*roundedRect, nullptr);
        CGContextBeginPath(ctx_);
        CGContextAddPath(ctx_, path);
        CGPathRelease(path);
        FillCurrentPath(brush, false);
    }
    void STDMETHODCALLTYPE DrawEllipse(const QUARTZ_ELLIPSE *ellipse, QuartzBrush *brush, FLOAT strokeWidth,
                                       QuartzStrokeStyle *strokeStyle) override
    {
        if (!ellipse || !Prepare())
            return;
        CGContextBeginPath(ctx_);
        CGContextAddEllipseInRect(ctx_, CGRectMake(ellipse->point.x - ellipse->radiusX,
                                                   ellipse->point.y - ellipse->radiusY, ellipse->radiusX * 2.0f,
                                                   ellipse->radiusY * 2.0f));
        StrokeCurrentPath(brush, strokeWidth, strokeStyle);
    }
    void STDMETHODCALLTYPE FillEllipse(const QUARTZ_ELLIPSE *ellipse, QuartzBrush *brush) override
    {
        if (!ellipse || !Prepare())
            return;
        CGContextBeginPath(ctx_);
        CGContextAddEllipseInRect(ctx_, CGRectMake(ellipse->point.x - ellipse->radiusX,
                                                   ellipse->point.y - ellipse->radiusY, ellipse->radiusX * 2.0f,
                                                   ellipse->radiusY * 2.0f));
        FillCurrentPath(brush, false);
    }
    void STDMETHODCALLTYPE DrawGeometry(QuartzGeometry *geometry, QuartzBrush *brush, FLOAT strokeWidth,
                                        QuartzStrokeStyle *strokeStyle) override
    {
        GeometryPaths *paths = AsGeometryPaths(geometry);
        if (!paths || !Prepare())
            return;
        CGContextBeginPath(ctx_);
        CGContextAddPath(ctx_, paths->StrokePath());
        StrokeCurrentPath(brush, strokeWidth, strokeStyle);
    }
    void STDMETHODCALLTYPE FillGeometry(QuartzGeometry *geometry, QuartzBrush *brush, QuartzBrush *) override
    {
        GeometryPaths *paths = AsGeometryPaths(geometry);
        if (!paths || !Prepare())
            return;
        CGContextBeginPath(ctx_);
        CGContextAddPath(ctx_, paths->FillPath());
        FillCurrentPath(brush, paths->EvenOdd());
    }
    void STDMETHODCALLTYPE FillOpacityMask(QuartzBitmap *opacityMask, QuartzBrush *brush, QUARTZ_OPACITY_MASK_CONTENT,
                                           const QUARTZ_RECT_F *destinationRectangle,
                                           const QUARTZ_RECT_F *sourceRectangle) override
    {
        CgBitmap *mask = AsCgBitmap(opacityMask);
        if (!mask || !Prepare())
            return;
        const QUARTZ_SIZE_F size = mask->GetSize();
        const QUARTZ_RECT_F dest = destinationRectangle ? *destinationRectangle : QUARTZ_RECT_F{0, 0, size.width, size.height};
        CGImageRef image = SourceImage(mask, sourceRectangle);
        if (!image)
            return;
        const CGRect rect = ToCGRect(dest);
        CGContextSaveGState(ctx_);
        CGContextTranslateCTM(ctx_, rect.origin.x, rect.origin.y + rect.size.height);
        CGContextScaleCTM(ctx_, 1.0, -1.0);
        CGContextClipToMask(ctx_, CGRectMake(0, 0, rect.size.width, rect.size.height), image);
        CGContextScaleCTM(ctx_, 1.0, -1.0);
        CGContextTranslateCTM(ctx_, -rect.origin.x, -(rect.origin.y + rect.size.height));
        CGContextBeginPath(ctx_);
        CGContextAddRect(ctx_, rect);
        FillCurrentPath(brush, false);
        CGContextRestoreGState(ctx_);
    }
    void STDMETHODCALLTYPE DrawBitmap(QuartzBitmap *bitmap, const QUARTZ_RECT_F *destinationRectangle, FLOAT opacity,
                                      QUARTZ_BITMAP_INTERPOLATION_MODE interpolationMode,
                                      const QUARTZ_RECT_F *sourceRectangle) override
    {
        DrawBitmapImpl(bitmap, destinationRectangle, opacity,
                       interpolationMode == QUARTZ_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR ? kCGInterpolationNone
                                                                                            : kCGInterpolationLow,
                       sourceRectangle);
    }
    void STDMETHODCALLTYPE DrawText(const WCHAR *string, UINT32 length, CoreTextFormat *format,
                                    const QUARTZ_RECT_F *layoutRect, QuartzBrush *brush, QUARTZ_DRAW_TEXT_OPTIONS options,
                                    CORETEXT_MEASURING_MODE) override
    {
        if (!string || !format || !layoutRect || !Prepare())
            return;
        CoreTextFactory *factory = SharedCoreTextFactory();
        CoreTextLayout *layout = nullptr;
        if (!factory || FAILED(factory->CreateTextLayout(string, length, format,
                                                         std::max(layoutRect->right - layoutRect->left, 0.0f),
                                                         std::max(layoutRect->bottom - layoutRect->top, 0.0f),
                                                         &layout)))
        {
            return;
        }
        DrawTextLayoutImpl({layoutRect->left, layoutRect->top}, layout, brush, options);
        layout->Release();
    }
    void STDMETHODCALLTYPE DrawTextLayout(QUARTZ_POINT_2F origin, CoreTextLayout *textLayout, QuartzBrush *brush,
                                          QUARTZ_DRAW_TEXT_OPTIONS options) override
    {
        if (!textLayout || !Prepare())
            return;
        DrawTextLayoutImpl(origin, textLayout, brush, options);
    }
    void STDMETHODCALLTYPE SetTransform(const QUARTZ_MATRIX_3X2_F *transform) override
    {
        if (transform)
            transform_ = *transform;
    }
    void STDMETHODCALLTYPE GetTransform(QUARTZ_MATRIX_3X2_F *transform) const override
    {
        *transform = transform_;
    }
    void STDMETHODCALLTYPE SetAntialiasMode(QUARTZ_ANTIALIAS_MODE mode) override
    {
        antialias_ = mode;
    }
    QUARTZ_ANTIALIAS_MODE STDMETHODCALLTYPE GetAntialiasMode() const override
    {
        return antialias_;
    }
    void STDMETHODCALLTYPE SetTextAntialiasMode(QUARTZ_TEXT_ANTIALIAS_MODE mode) override
    {
        textAntialias_ = mode;
    }
    QUARTZ_TEXT_ANTIALIAS_MODE STDMETHODCALLTYPE GetTextAntialiasMode() const override
    {
        return textAntialias_;
    }
    void STDMETHODCALLTYPE SetTextRenderingParams(CoreTextRenderingParams *) override
    {
    }
    void STDMETHODCALLTYPE GetTextRenderingParams(CoreTextRenderingParams **params) const override
    {
        *params = nullptr;
    }
    void STDMETHODCALLTYPE SetTags(QUARTZ_TAG tag1, QUARTZ_TAG tag2) override
    {
        tag1_ = tag1;
        tag2_ = tag2;
    }
    void STDMETHODCALLTYPE GetTags(QUARTZ_TAG *tag1, QUARTZ_TAG *tag2) const override
    {
        if (tag1)
            *tag1 = tag1_;
        if (tag2)
            *tag2 = tag2_;
    }
    void STDMETHODCALLTYPE PushLayer(const QUARTZ_LAYER_PARAMETERS *params, QuartzLayer *) override
    {
        if (!params)
            return;
        PushLayerImpl(params->contentBounds, params->geometricMask, params->maskAntialiasMode, params->maskTransform,
                      params->opacity);
    }
    void STDMETHODCALLTYPE PushLayer(const QUARTZ_LAYER_PARAMETERS1 *params, QuartzLayer *) override
    {
        if (!params)
            return;
        PushLayerImpl(params->contentBounds, params->geometricMask, params->maskAntialiasMode, params->maskTransform,
                      params->opacity);
    }
    void STDMETHODCALLTYPE PopLayer() override
    {
        PopEntry();
    }
    HRESULT STDMETHODCALLTYPE Flush(QUARTZ_TAG *tag1, QUARTZ_TAG *tag2) override
    {
        GetTags(tag1, tag2);
        if (ctx_)
            CGContextFlush(ctx_);
        return S_OK;
    }
    void STDMETHODCALLTYPE SaveDrawingState(QuartzDrawingStateBlock *) const override
    {
    }
    void STDMETHODCALLTYPE RestoreDrawingState(QuartzDrawingStateBlock *) override
    {
    }
    void STDMETHODCALLTYPE PushAxisAlignedClip(const QUARTZ_RECT_F *clipRect, QUARTZ_ANTIALIAS_MODE mode) override
    {
        if (!drawing_)
            return;
        Entry entry;
        stack_.push_back(entry);
        if (!ctx_ || !clipRect)
            return;
        CGContextSaveGState(ctx_);
        stack_.back().saved = true;
        ApplyTransform();
        CGRect rect = ToCGRect(*clipRect);
        if (mode == QUARTZ_ANTIALIAS_MODE_ALIASED)
        {
            // 对齐到设备像素，边缘没有半透明过渡。
            CGRect device = CGContextConvertRectToDeviceSpace(ctx_, rect);
            device = CGRectMake(std::round(CGRectGetMinX(device)), std::round(CGRectGetMinY(device)), 0, 0);
            const CGRect deviceFull = CGContextConvertRectToDeviceSpace(ctx_, rect);
            device.size.width = std::round(CGRectGetMaxX(deviceFull)) - device.origin.x;
            device.size.height = std::round(CGRectGetMaxY(deviceFull)) - device.origin.y;
            rect = CGContextConvertRectToUserSpace(ctx_, device);
        }
        CGContextClipToRect(ctx_, rect);
    }
    void STDMETHODCALLTYPE PopAxisAlignedClip() override
    {
        PopEntry();
    }
    void STDMETHODCALLTYPE Clear(const QUARTZ_COLOR_F *clearColor) override
    {
        if (!drawing_ || !ctx_)
            return;
        const QUARTZ_COLOR_F color = clearColor ? *clearColor : QUARTZ_COLOR_F{0, 0, 0, 0};
        CGContextSaveGState(ctx_);
        // 设备空间里铺满（Clear 不受变换影响，只受裁剪限制）。
        CGContextConcatCTM(ctx_, CGAffineTransformInvert(CGContextGetCTM(ctx_)));
        CGContextSetBlendMode(ctx_, kCGBlendModeCopy);
        SetFill(ctx_, color, 1.0f);
        CGContextFillRect(ctx_, CGContextGetClipBoundingBox(ctx_));
        CGContextRestoreGState(ctx_);
    }
    void STDMETHODCALLTYPE BeginDraw() override
    {
        if (drawing_)
            return;
        drawing_ = true;
        BindContext();
    }
    HRESULT STDMETHODCALLTYPE EndDraw(QUARTZ_TAG *tag1, QUARTZ_TAG *tag2) override
    {
        GetTags(tag1, tag2);
        if (!drawing_)
            return QUARTZERR_WRONG_STATE;
        const bool unbalanced = !stack_.empty();
        while (!stack_.empty())
            PopEntry();
        UnbindContext();
        drawing_ = false;
        return unbalanced ? QUARTZERR_POP_CALL_DID_NOT_MATCH_PUSH : S_OK;
    }
    QUARTZ_PIXEL_FORMAT STDMETHODCALLTYPE GetPixelFormat() const override
    {
        return Quartz::PixelFormat(QUARTZ_FORMAT_B8G8R8A8_UNORM, QUARTZ_ALPHA_MODE_PREMULTIPLIED);
    }
    void STDMETHODCALLTYPE SetDpi(FLOAT dpiX, FLOAT dpiY) override
    {
        if (dpiX <= 0.0f || dpiY <= 0.0f)
        {
            dpiX = dpiY = NativeDpi();
        }
        dpiX_ = dpiX;
        dpiY_ = dpiY;
        if (drawing_ && ctx_)
        {
            // 绘制中改 DPI：重新计算基准。
            base_ = CGAffineTransformConcat(CGAffineTransformMakeScale(dpiX_ / nativeDpiAtBind_, dpiY_ / nativeDpiAtBind_),
                                            bindCtm_);
        }
    }
    void STDMETHODCALLTYPE GetDpi(FLOAT *dpiX, FLOAT *dpiY) const override
    {
        if (dpiX)
            *dpiX = dpiX_;
        if (dpiY)
            *dpiY = dpiY_;
    }
    QUARTZ_SIZE_F STDMETHODCALLTYPE GetSize() const override
    {
        const QUARTZ_SIZE_U pixels = GetPixelSize();
        return {pixels.width * 96.0f / dpiX_, pixels.height * 96.0f / dpiY_};
    }
    QUARTZ_SIZE_U STDMETHODCALLTYPE GetPixelSize() const override
    {
        if (CgBitmap *bitmap = AsCgBitmap(target_))
        {
            return bitmap->GetPixelSize();
        }
        HostSurface surface;
        if (hwnd_ && GetHostSurface(hwnd_, &surface))
        {
            return {static_cast<UINT32>(std::lround(surface.width * surface.backingScale)),
                    static_cast<UINT32>(std::lround(surface.height * surface.backingScale))};
        }
        return {1, 1};
    }
    UINT32 STDMETHODCALLTYPE GetMaximumBitmapSize() const override
    {
        return 16384;
    }
    BOOL STDMETHODCALLTYPE IsSupported(const QUARTZ_RENDER_TARGET_PROPERTIES *) const override
    {
        return TRUE;
    }

    // ---- QuartzBitmapRenderTarget / QuartzHwndRenderTarget -------------------------------------
    HRESULT STDMETHODCALLTYPE GetBitmap(QuartzBitmap **bitmap) override
    {
        CgBitmap *cg = AsCgBitmap(target_);
        if (!cg)
        {
            *bitmap = nullptr;
            return E_FAIL;
        }
        cg->AddRef();
        *bitmap = cg;
        return S_OK;
    }
    QUARTZ_WINDOW_STATE STDMETHODCALLTYPE CheckWindowState() override
    {
        return QUARTZ_WINDOW_STATE_NONE;
    }
    HRESULT STDMETHODCALLTYPE Resize(const QUARTZ_SIZE_U *) override
    {
        // 窗口目标的大小始终跟着窗口走。
        return S_OK;
    }
    HWND STDMETHODCALLTYPE GetHwnd() const override
    {
        return hwnd_;
    }

    // ---- QuartzDeviceContext ------------------------------------------------------------------
    HRESULT STDMETHODCALLTYPE CreateBitmap(QUARTZ_SIZE_U size, const void *sourceData, UINT32 pitch,
                                           const QUARTZ_BITMAP_PROPERTIES1 *properties, QuartzBitmap1 **bitmap) override
    {
        const QUARTZ_BITMAP_PROPERTIES1 props = properties ? *properties : Quartz::BitmapProperties1();
        auto *created = new CgBitmap(Factory(), size.width, size.height, props.dpiX > 0 ? props.dpiX : dpiX_,
                                     props.dpiY > 0 ? props.dpiY : dpiY_, props.pixelFormat, props.bitmapOptions);
        if (sourceData)
        {
            created->CopyFromMemory(nullptr, sourceData, pitch);
        }
        return msimeui::apple::com::Hand<QuartzBitmap1>(created, bitmap);
    }
    HRESULT STDMETHODCALLTYPE CreateBitmapFromImageIOBitmap(ImageIOBitmapSource *source,
                                                        const QUARTZ_BITMAP_PROPERTIES1 *properties,
                                                        QuartzBitmap1 **bitmap) override
    {
        return CreateBitmapFromWicImpl(source, properties ? *properties : Quartz::BitmapProperties1(), bitmap);
    }
    HRESULT STDMETHODCALLTYPE CreateEffect(REFCLSID effectId, QuartzEffect **effect) override
    {
        if (effectId == CLSID_QuartzGaussianBlur)
        {
            return CreateGaussianBlurEffect(effect);
        }
        *effect = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE CreateImageBrush(QuartzImage *image, const QUARTZ_IMAGE_BRUSH_PROPERTIES *imageProps,
                                               const QUARTZ_BRUSH_PROPERTIES *brushProps,
                                               QuartzImageBrush **brush) override
    {
        return msimeui::apple::com::Hand<QuartzImageBrush>(new CgImageBrush(Factory(), image, imageProps, brushProps), brush);
    }
    void STDMETHODCALLTYPE GetDevice(QuartzDevice **device) const override
    {
        // 窗口目标和从它派生的兼容目标共用一个“设备”：资源（阴影位图缓存等）按设备识别。
        if (!device_)
        {
            device_ = new StubDevice(Factory());
        }
        device_->AddRef();
        *device = device_;
    }
    void STDMETHODCALLTYPE SetTarget(QuartzImage *image) override
    {
        if (image == target_)
            return;
        const bool rebind = drawing_;
        if (rebind)
        {
            while (!stack_.empty())
                PopEntry();
            UnbindContext();
        }
        if (image)
            image->AddRef();
        if (target_)
            target_->Release();
        target_ = image;
        if (CgBitmap *bitmap = AsCgBitmap(target_))
        {
            bitmap->GetDpi(&dpiX_, &dpiY_);
        }
        else if (target_ && target_ == windowImage_)
        {
            dpiX_ = dpiY_ = NativeDpi();
        }
        if (rebind)
            BindContext();
    }
    void STDMETHODCALLTYPE GetTarget(QuartzImage **image) const override
    {
        *image = target_;
        if (target_)
            target_->AddRef();
    }
    void STDMETHODCALLTYPE SetPrimitiveBlend(QUARTZ_PRIMITIVE_BLEND blend) override
    {
        primitiveBlend_ = blend;
    }
    QUARTZ_PRIMITIVE_BLEND STDMETHODCALLTYPE GetPrimitiveBlend() const override
    {
        return primitiveBlend_;
    }
    void STDMETHODCALLTYPE SetUnitMode(QUARTZ_UNIT_MODE mode) override
    {
        unitMode_ = mode;
    }
    QUARTZ_UNIT_MODE STDMETHODCALLTYPE GetUnitMode() const override
    {
        return unitMode_;
    }
    void STDMETHODCALLTYPE DrawImage(QuartzImage *image, const QUARTZ_POINT_2F *targetOffset,
                                     const QUARTZ_RECT_F *imageRectangle, QUARTZ_INTERPOLATION_MODE interpolationMode,
                                     QUARTZ_COMPOSITE_MODE compositeMode) override
    {
        if (!image || !Prepare())
            return;
        const QUARTZ_POINT_2F offset = targetOffset ? *targetOffset : QUARTZ_POINT_2F{0, 0};
        CGContextSaveGState(ctx_);
        CGContextSetBlendMode(ctx_, ToBlend(compositeMode));
        CGContextSetInterpolationQuality(ctx_, interpolationMode == QUARTZ_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                                                   ? kCGInterpolationNone
                                                   : kCGInterpolationLow);
        if (CgBitmap *bitmap = AsCgBitmap(image))
        {
            const QUARTZ_SIZE_F size = bitmap->GetSize();
            const QUARTZ_RECT_F source = imageRectangle ? *imageRectangle : QUARTZ_RECT_F{0, 0, size.width, size.height};
            if (CGImageRef cg = SourceImage(bitmap, &source))
            {
                DrawImageFlipped(ctx_, cg, CGRectMake(offset.x, offset.y, source.right - source.left,
                                                      source.bottom - source.top));
            }
        }
        else
        {
            CGImageRef result = nullptr;
            QUARTZ_POINT_2F origin = {};
            QUARTZ_SIZE_F size = {};
            if (RenderEffectImage(image, &result, &origin, &size) && result)
            {
                DrawImageFlipped(ctx_, result, CGRectMake(offset.x + origin.x, offset.y + origin.y, size.width,
                                                          size.height));
            }
        }
        CGContextRestoreGState(ctx_);
    }
    void STDMETHODCALLTYPE DrawBitmap(QuartzBitmap *bitmap, const QUARTZ_RECT_F *destinationRectangle, FLOAT opacity,
                                      QUARTZ_INTERPOLATION_MODE interpolationMode, const QUARTZ_RECT_F *sourceRectangle,
                                      const QUARTZ_MATRIX_4X4_F *) override
    {
        CGInterpolationQuality quality = kCGInterpolationLow;
        if (interpolationMode == QUARTZ_INTERPOLATION_MODE_NEAREST_NEIGHBOR)
            quality = kCGInterpolationNone;
        else if (interpolationMode == QUARTZ_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC)
            quality = kCGInterpolationHigh;
        else if (interpolationMode != QUARTZ_INTERPOLATION_MODE_LINEAR)
            quality = kCGInterpolationMedium;
        DrawBitmapImpl(bitmap, destinationRectangle, opacity, quality, sourceRectangle);
    }

    // ---- QuartzDeviceContext5 -----------------------------------------------------------------
    HRESULT STDMETHODCALLTYPE CreateSvgDocument(IStream *stream, QUARTZ_SIZE_F viewportSize,
                                                QuartzSvgDocument **document) override
    {
        return msimeui::apple::CreateSvgDocument(Factory(), stream, viewportSize, document);
    }
    void STDMETHODCALLTYPE DrawSvgDocument(QuartzSvgDocument *document) override
    {
        if (!document || !Prepare())
            return;
        CGContextSaveGState(ctx_);
        msimeui::apple::DrawSvgDocument(document, ctx_);
        CGContextRestoreGState(ctx_);
    }

  private:
    struct Entry
    {
        bool saved = false;
        bool transparencyLayer = false;
    };

    FLOAT NativeDpi() const
    {
        if (AsCgBitmap(target_))
        {
            return 96.0f;
        }
        HostSurface surface;
        if (hwnd_ && GetHostSurface(hwnd_, &surface))
        {
            return static_cast<FLOAT>(96.0 * surface.backingScale);
        }
        return 96.0f;
    }

    void BindContext()
    {
        ctx_ = nullptr;
        if (CgBitmap *bitmap = AsCgBitmap(target_))
        {
            if (bitmap->GetOptions() & QUARTZ_BITMAP_OPTIONS_TARGET)
            {
                CGContextRef context = bitmap->TargetContext();
                if (context)
                {
                    bitmap->WillModify();
                    ctx_ = context;
                    CGContextSaveGState(ctx_);
                    const QUARTZ_SIZE_U pixels = bitmap->GetPixelSize();
                    // 像素空间（Y 向上）→ 左上原点、Y 向下的像素坐标。
                    bindCtm_ = CGAffineTransformConcat(CGAffineTransformMake(1, 0, 0, -1, 0, pixels.height),
                                                       CGContextGetCTM(ctx_));
                    nativeDpiAtBind_ = 96.0f;
                }
            }
        }
        else if (target_ == windowImage_ && hwnd_)
        {
            HostSurface surface;
            if (GetHostSurface(hwnd_, &surface) && surface.paintContext)
            {
                ctx_ = surface.paintContext;
                CGContextSaveGState(ctx_);
                bindCtm_ = CGContextGetCTM(ctx_);
                nativeDpiAtBind_ = static_cast<FLOAT>(96.0 * surface.backingScale);
            }
        }
        if (ctx_)
        {
            base_ = CGAffineTransformConcat(
                CGAffineTransformMakeScale(dpiX_ / nativeDpiAtBind_, dpiY_ / nativeDpiAtBind_), bindCtm_);
            CGContextSetFillColorSpace(ctx_, SrgbColorSpace());
            CGContextSetStrokeColorSpace(ctx_, SrgbColorSpace());
            CGContextSetInterpolationQuality(ctx_, kCGInterpolationLow);
            CGContextSetShouldSmoothFonts(ctx_, false);
        }
    }

    void UnbindContext()
    {
        if (!ctx_)
            return;
        CGContextRestoreGState(ctx_);
        if (CgBitmap *bitmap = AsCgBitmap(target_))
        {
            CGContextFlush(ctx_);
            bitmap->WillModify();
        }
        ctx_ = nullptr;
    }

    // 绘制前：在绘制中、有上下文，并且 CTM 已对齐当前变换。
    bool Prepare()
    {
        if (!drawing_ || !ctx_ || skipDraw_)
        {
            return false;
        }
        ApplyTransform();
        if (skipDraw_)
        {
            return false;
        }
        CGContextSetShouldAntialias(ctx_, antialias_ == QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE);
        CGContextSetBlendMode(ctx_, primitiveBlend_ == QUARTZ_PRIMITIVE_BLEND_COPY ? kCGBlendModeCopy
                                                                                : kCGBlendModeNormal);
        return true;
    }

    void ApplyTransform()
    {
        const CGAffineTransform desired = CGAffineTransformConcat(ToCG(transform_), base_);
        const CGAffineTransform current = CGContextGetCTM(ctx_);
        if (SameTransform(desired, current))
        {
            return;
        }
        const double det = current.a * current.d - current.b * current.c;
        const double desiredDet = desired.a * desired.d - desired.b * desired.c;
        if (std::fabs(det) < 1e-12 || std::fabs(desiredDet) < 1e-12)
        {
            // 退化的变换下什么都看不见；不能把 CTM 设成奇异矩阵，否则之后恢复不回来。
            skipDraw_ = std::fabs(desiredDet) < 1e-12;
            return;
        }
        CGContextConcatCTM(ctx_, CGAffineTransformConcat(desired, CGAffineTransformInvert(current)));
    }

    void PopEntry()
    {
        if (stack_.empty())
            return;
        const Entry entry = stack_.back();
        stack_.pop_back();
        if (ctx_)
        {
            if (entry.transparencyLayer)
                CGContextEndTransparencyLayer(ctx_);
            if (entry.saved)
                CGContextRestoreGState(ctx_);
        }
    }

    void PushLayerImpl(const QUARTZ_RECT_F &contentBounds, QuartzGeometry *mask, QUARTZ_ANTIALIAS_MODE maskAntialias,
                       const QUARTZ_MATRIX_3X2_F &maskTransform, FLOAT opacity)
    {
        if (!drawing_)
            return;
        stack_.push_back({});
        if (!ctx_)
            return;
        CGContextSaveGState(ctx_);
        stack_.back().saved = true;
        ApplyTransform();
        if (!IsInfiniteRect(contentBounds))
        {
            CGContextClipToRect(ctx_, ToCGRect(contentBounds));
        }
        if (GeometryPaths *paths = AsGeometryPaths(mask))
        {
            const CGAffineTransform t = ToCG(maskTransform);
            CGPathRef path = CGPathCreateCopyByTransformingPath(paths->FillPath(), &t);
            CGContextSetShouldAntialias(ctx_, maskAntialias == QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE);
            CGContextBeginPath(ctx_);
            CGContextAddPath(ctx_, path);
            CGPathRelease(path);
            if (paths->EvenOdd())
                CGContextEOClip(ctx_);
            else
                CGContextClip(ctx_);
        }
        if (opacity < 1.0f)
        {
            CGContextSetAlpha(ctx_, std::max(opacity, 0.0f));
            CGContextBeginTransparencyLayer(ctx_, nullptr);
            stack_.back().transparencyLayer = true;
        }
    }

    // 当前路径用画刷填充。
    void FillCurrentPath(QuartzBrush *brush, bool evenOdd)
    {
        if (!brush)
        {
            CGContextBeginPath(ctx_);
            return;
        }
        QUARTZ_COLOR_F color;
        if (auto *solid = dynamic_cast<CgSolidBrush *>(brush))
        {
            SetFill(ctx_, solid->GetColor(), solid->GetOpacity());
            if (evenOdd)
                CGContextEOFillPath(ctx_);
            else
                CGContextFillPath(ctx_);
            return;
        }
        if (BrushSolidColor(brush, &color))
        {
            SetFill(ctx_, color, 1.0f);
            if (evenOdd)
                CGContextEOFillPath(ctx_);
            else
                CGContextFillPath(ctx_);
            return;
        }
        CGContextSaveGState(ctx_);
        if (evenOdd)
            CGContextEOClip(ctx_);
        else
            CGContextClip(ctx_);
        FillClipWithPattern(brush);
        CGContextRestoreGState(ctx_);
    }

    void StrokeCurrentPath(QuartzBrush *brush, FLOAT strokeWidth, QuartzStrokeStyle *strokeStyle)
    {
        if (!brush)
        {
            CGContextBeginPath(ctx_);
            return;
        }
        CGContextSetLineWidth(ctx_, strokeWidth);
        if (auto *style = dynamic_cast<CgStrokeStyle *>(strokeStyle))
            style->Apply(ctx_, strokeWidth);
        else
            ApplyDefaultStroke(ctx_);
        QUARTZ_COLOR_F color;
        if (BrushSolidColor(brush, &color))
        {
            SetStroke(ctx_, color, 1.0f);
            CGContextStrokePath(ctx_);
            return;
        }
        CGContextSaveGState(ctx_);
        CGContextReplacePathWithStrokedPath(ctx_);
        CGContextClip(ctx_);
        FillClipWithPattern(brush);
        CGContextRestoreGState(ctx_);
    }

    // 在当前裁剪区里铺位图/图像画刷。
    void FillClipWithPattern(QuartzBrush *brush)
    {
        PatternBrushState state;
        if (auto *imageBrush = dynamic_cast<CgImageBrush *>(brush))
            state = imageBrush->State();
        else if (auto *bitmapBrush = dynamic_cast<CgBitmapBrush *>(brush))
            state = bitmapBrush->State();
        else
            return;
        CgBitmap *bitmap = AsCgBitmap(state.bitmap);
        if (!bitmap)
            return;
        const QUARTZ_SIZE_F full = bitmap->GetSize();
        const QUARTZ_RECT_F source = state.hasSourceRect ? state.sourceRect : QUARTZ_RECT_F{0, 0, full.width, full.height};
        const CGFloat tileW = source.right - source.left;
        const CGFloat tileH = source.bottom - source.top;
        if (tileW <= 0 || tileH <= 0)
            return;
        CGImageRef image = SourceImage(bitmap, &source);
        if (!image)
            return;
        CGContextConcatCTM(ctx_, ToCG(state.transform));
        CGContextSetAlpha(ctx_, state.opacity);
        CGContextSetInterpolationQuality(ctx_, state.interpolation);
        const CGRect clip = CGContextGetClipBoundingBox(ctx_);
        long x0 = 0, x1 = 0, y0 = 0, y1 = 0;
        if (state.extendX != QUARTZ_EXTEND_MODE_CLAMP)
        {
            x0 = static_cast<long>(std::floor(CGRectGetMinX(clip) / tileW));
            x1 = static_cast<long>(std::ceil(CGRectGetMaxX(clip) / tileW)) - 1;
        }
        if (state.extendY != QUARTZ_EXTEND_MODE_CLAMP)
        {
            y0 = static_cast<long>(std::floor(CGRectGetMinY(clip) / tileH));
            y1 = static_cast<long>(std::ceil(CGRectGetMaxY(clip) / tileH)) - 1;
        }
        if ((x1 - x0 + 1) * (y1 - y0 + 1) > 20000)
            return;
        for (long ty = y0; ty <= y1; ++ty)
        {
            for (long tx = x0; tx <= x1; ++tx)
            {
                DrawImageFlipped(ctx_, image, CGRectMake(tx * tileW, ty * tileH, tileW, tileH));
            }
        }
    }

    // 源矩形（DIP）对应的子图。
    CGImageRef SourceImage(CgBitmap *bitmap, const QUARTZ_RECT_F *sourceDips)
    {
        if (!sourceDips)
            return bitmap->Image();
        const CGFloat sx = bitmap->DpiX() / 96.0f;
        const CGFloat sy = bitmap->DpiY() / 96.0f;
        const CGRect pixels = CGRectMake(sourceDips->left * sx, sourceDips->top * sy,
                                         (sourceDips->right - sourceDips->left) * sx,
                                         (sourceDips->bottom - sourceDips->top) * sy);
        return bitmap->CroppedImage(pixels);
    }

    void DrawBitmapImpl(QuartzBitmap *bitmap, const QUARTZ_RECT_F *destinationRectangle, FLOAT opacity,
                        CGInterpolationQuality quality, const QUARTZ_RECT_F *sourceRectangle)
    {
        CgBitmap *cg = AsCgBitmap(bitmap);
        if (!cg || opacity <= 0.0f || !Prepare())
            return;
        if (cg->GetOptions() & QUARTZ_BITMAP_OPTIONS_CANNOT_DRAW)
            return;
        const QUARTZ_SIZE_F size = cg->GetSize();
        QUARTZ_RECT_F dest =
            destinationRectangle ? *destinationRectangle : QUARTZ_RECT_F{0, 0, size.width, size.height};
        if (antialias_ == QUARTZ_ANTIALIAS_MODE_ALIASED)
        {
            // 无抗锯齿时按像素中心规则取整（边落在像素中心左侧的像素不画），相邻的切片不会重叠也不会留缝。
            const CGRect device = CGContextConvertRectToDeviceSpace(ctx_, ToCGRect(dest));
            const CGFloat left = std::round(CGRectGetMinX(device));
            const CGFloat top = std::round(CGRectGetMinY(device));
            const CGFloat right = std::round(CGRectGetMaxX(device));
            const CGFloat bottom = std::round(CGRectGetMaxY(device));
            if (right <= left || bottom <= top)
                return;
            const CGRect snapped =
                CGContextConvertRectToUserSpace(ctx_, CGRectMake(left, top, right - left, bottom - top));
            dest = {static_cast<FLOAT>(CGRectGetMinX(snapped)), static_cast<FLOAT>(CGRectGetMinY(snapped)),
                    static_cast<FLOAT>(CGRectGetMaxX(snapped)), static_cast<FLOAT>(CGRectGetMaxY(snapped))};
        }
        const QUARTZ_RECT_F source = sourceRectangle ? *sourceRectangle : QUARTZ_RECT_F{0, 0, size.width, size.height};
        const CGFloat sourceWidth = source.right - source.left;
        const CGFloat sourceHeight = source.bottom - source.top;
        if (sourceWidth <= 0 || sourceHeight <= 0 || dest.right <= dest.left || dest.bottom <= dest.top)
            return;
        // 源矩形可以落在像素之间：裁出包住它的整像素子图，按同样的比例放大目标矩形，再裁回目标矩形。
        const CGFloat sx = cg->DpiX() / 96.0f;
        const CGFloat sy = cg->DpiY() / 96.0f;
        const CGRect sourcePixels = CGRectMake(source.left * sx, source.top * sy, sourceWidth * sx, sourceHeight * sy);
        const CGRect integral = CGRectIntersection(CGRectIntegral(sourcePixels),
                                                   CGRectMake(0, 0, cg->Width(), cg->Height()));
        CGImageRef image = cg->CroppedImage(integral);
        if (!image)
            return;
        const CGFloat scaleX = (dest.right - dest.left) / (sourceWidth * sx);
        const CGFloat scaleY = (dest.bottom - dest.top) / (sourceHeight * sy);
        const CGRect drawn = CGRectMake(dest.left - (sourcePixels.origin.x - integral.origin.x) * scaleX,
                                        dest.top - (sourcePixels.origin.y - integral.origin.y) * scaleY,
                                        integral.size.width * scaleX, integral.size.height * scaleY);
        CGContextSaveGState(ctx_);
        CGContextSetAlpha(ctx_, std::min(opacity, 1.0f));
        CGContextSetInterpolationQuality(ctx_, quality);
        if (!CGRectEqualToRect(drawn, ToCGRect(dest)))
            CGContextClipToRect(ctx_, ToCGRect(dest));
        DrawImageFlipped(ctx_, image, drawn);
        CGContextRestoreGState(ctx_);
    }

    void DrawTextLayoutImpl(QUARTZ_POINT_2F origin, CoreTextLayout *layout, QuartzBrush *brush,
                            QUARTZ_DRAW_TEXT_OPTIONS options)
    {
        TextDrawOptions draw;
        if (!BrushSolidColor(brush, &draw.defaultColor))
            draw.defaultColor = {0, 0, 0, brush ? 1.0f : 0.0f};
        draw.clip = (options & QUARTZ_DRAW_TEXT_OPTIONS_CLIP) != 0;
        draw.antialias = textAntialias_ != QUARTZ_TEXT_ANTIALIAS_MODE_ALIASED;
        CGContextSaveGState(ctx_);
        msimeui::apple::DrawTextLayout(layout, ctx_, origin.x, origin.y, draw);
        CGContextRestoreGState(ctx_);
    }

    HRESULT CreateBitmapFromWicImpl(ImageIOBitmapSource *source, const QUARTZ_BITMAP_PROPERTIES1 &props,
                                    QuartzBitmap1 **bitmap)
    {
        *bitmap = nullptr;
        if (!source)
            return E_INVALIDARG;
        UINT width = 0;
        UINT height = 0;
        ImageIOPixelFormatGUID format = {};
        if (FAILED(source->GetSize(&width, &height)) || width == 0 || height == 0 ||
            FAILED(source->GetPixelFormat(&format)))
        {
            return E_FAIL;
        }
        ImageIOBitmapSource *pixels = source;
        ImageIOFormatConverter *converter = nullptr;
        ImageIOImagingFactory *imaging = nullptr;
        if (format != ImageIOPixelFormat32bppPBGRA && format != ImageIOPixelFormat32bppBGR)
        {
            if (FAILED(CoCreateInstance(CLSID_ImageIOImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        __uuidof(ImageIOImagingFactory), reinterpret_cast<void **>(&imaging))) ||
                FAILED(imaging->CreateFormatConverter(&converter)) ||
                FAILED(converter->Initialize(source, ImageIOPixelFormat32bppPBGRA, ImageIOBitmapDitherTypeNone, nullptr,
                                             0.0, ImageIOBitmapPaletteTypeMedianCut)))
            {
                if (converter)
                    converter->Release();
                if (imaging)
                    imaging->Release();
                return IMAGEIO_ERR_UNSUPPORTEDPIXELFORMAT;
            }
            pixels = converter;
        }
        QUARTZ_PIXEL_FORMAT pixelFormat = props.pixelFormat;
        if (format == ImageIOPixelFormat32bppBGR && pixelFormat.alphaMode == QUARTZ_ALPHA_MODE_UNKNOWN)
            pixelFormat.alphaMode = QUARTZ_ALPHA_MODE_IGNORE;
        auto *created = new CgBitmap(Factory(), width, height, props.dpiX > 0 ? props.dpiX : 96.0f,
                                     props.dpiY > 0 ? props.dpiY : 96.0f, pixelFormat, props.bitmapOptions);
        created->WillModify();
        const HRESULT hr = pixels->CopyPixels(nullptr, static_cast<UINT>(created->Stride()),
                                              static_cast<UINT>(created->Stride() * height), created->Pixels());
        if (converter)
            converter->Release();
        if (imaging)
            imaging->Release();
        if (FAILED(hr))
        {
            created->Release();
            return hr;
        }
        *bitmap = created;
        return S_OK;
    }

    Kind kind_;
    mutable QuartzDevice *device_ = nullptr;
    HWND hwnd_ = nullptr;
    QuartzImage *target_ = nullptr;
    WindowSurfaceImage *windowImage_ = nullptr;
    CGContextRef ctx_ = nullptr;
    CGAffineTransform bindCtm_ = CGAffineTransformIdentity;
    CGAffineTransform base_ = CGAffineTransformIdentity;
    FLOAT nativeDpiAtBind_ = 96.0f;
    FLOAT dpiX_ = 96.0f;
    FLOAT dpiY_ = 96.0f;
    QUARTZ_MATRIX_3X2_F transform_;
    QUARTZ_ANTIALIAS_MODE antialias_ = QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE;
    QUARTZ_TEXT_ANTIALIAS_MODE textAntialias_ = QUARTZ_TEXT_ANTIALIAS_MODE_DEFAULT;
    QUARTZ_PRIMITIVE_BLEND primitiveBlend_ = QUARTZ_PRIMITIVE_BLEND_SOURCE_OVER;
    QUARTZ_UNIT_MODE unitMode_ = QUARTZ_UNIT_MODE_DIPS;
    QUARTZ_TAG tag1_ = 0;
    QUARTZ_TAG tag2_ = 0;
    std::vector<Entry> stack_;
    bool drawing_ = false;
    bool skipDraw_ = false;
};

HRESULT CreateWindowRenderTarget(QuartzFactory *factory, const QUARTZ_RENDER_TARGET_PROPERTIES *properties,
                                 const QUARTZ_HWND_RENDER_TARGET_PROPERTIES *hwndProperties,
                                 QuartzHwndRenderTarget **out)
{
    if (!hwndProperties || !out)
    {
        return E_INVALIDARG;
    }
    HostSurface surface;
    if (!GetHostSurface(hwndProperties->hwnd, &surface))
    {
        *out = nullptr;
        return E_INVALIDARG;
    }
    auto *target = new CgRenderTarget(factory, CgRenderTarget::Kind::Window);
    target->InitWindow(hwndProperties->hwnd, properties ? properties->dpiX : 0.0f);
    return msimeui::apple::com::Hand<QuartzHwndRenderTarget>(target, out);
}
} // namespace msimeui::apple
