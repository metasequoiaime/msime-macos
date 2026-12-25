// Quartz 工厂与高斯模糊效果。
#include "quartz_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace msimeui::apple
{
namespace
{
class CgFactory final : public ComObject<QuartzFactory1>
{
  public:
    HRESULT STDMETHODCALLTYPE ReloadSystemMetrics() override
    {
        return S_OK;
    }
    void STDMETHODCALLTYPE GetDesktopDpi(FLOAT *dpiX, FLOAT *dpiY) override
    {
        // 逻辑单位就是 point（docs/PORTING.md）
        if (dpiX)
            *dpiX = 96.0f;
        if (dpiY)
            *dpiY = 96.0f;
    }
    HRESULT STDMETHODCALLTYPE CreateRectangleGeometry(const QUARTZ_RECT_F *rect, QuartzRectangleGeometry **out) override
    {
        return rect ? msimeui::apple::CreateRectangleGeometry(this, *rect, out) : E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE CreateRoundedRectangleGeometry(const QUARTZ_ROUNDED_RECT *rect,
                                                             QuartzRoundedRectangleGeometry **out) override
    {
        return rect ? msimeui::apple::CreateRoundedRectangleGeometry(this, *rect, out) : E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE CreateEllipseGeometry(const QUARTZ_ELLIPSE *ellipse, QuartzEllipseGeometry **out) override
    {
        return ellipse ? msimeui::apple::CreateEllipseGeometry(this, *ellipse, out) : E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE CreatePathGeometry(QuartzPathGeometry **out) override
    {
        return msimeui::apple::CreatePathGeometry(this, out);
    }
    HRESULT STDMETHODCALLTYPE CreateStrokeStyle(const QUARTZ_STROKE_STYLE_PROPERTIES *properties, const FLOAT *dashes,
                                                UINT32 dashCount, QuartzStrokeStyle **out) override
    {
        const QUARTZ_STROKE_STYLE_PROPERTIES props = properties ? *properties : Quartz::StrokeStyleProperties();
        return msimeui::apple::com::Hand<QuartzStrokeStyle>(new CgStrokeStyle(this, props, dashes, dashCount), out);
    }
    HRESULT STDMETHODCALLTYPE CreateDrawingStateBlock(const QUARTZ_DRAWING_STATE_DESCRIPTION *, CoreTextRenderingParams *,
                                                      QuartzDrawingStateBlock **out) override
    {
        *out = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE CreateHwndRenderTarget(const QUARTZ_RENDER_TARGET_PROPERTIES *properties,
                                                     const QUARTZ_HWND_RENDER_TARGET_PROPERTIES *hwndProperties,
                                                     QuartzHwndRenderTarget **out) override
    {
        return CreateWindowRenderTarget(this, properties, hwndProperties, out);
    }
};

// ---- 高斯模糊 ------------------------------------------------------------------------------
class GaussianBlur;

class EffectOutput final : public ComObject<QuartzImage>
{
  public:
    explicit EffectOutput(GaussianBlur *effect) : effect_(effect)
    {
    }
    void STDMETHODCALLTYPE GetFactory(QuartzFactory **factory) const override
    {
        *factory = nullptr;
    }
    GaussianBlur *Effect() const
    {
        return effect_;
    }

  private:
    GaussianBlur *effect_; // 效果持有输出，输出不反向持有
};

// 沿列做一次盒式模糊：一行一行地推进滑动窗口，内层循环可以向量化，也不会跨行跳着访问内存。
void BoxBlurColumns(const std::vector<float> &in, std::vector<float> &out, std::vector<float> &acc, size_t width,
                    size_t height, int box)
{
    const long radius = (box - 1) / 2;
    const long rows = static_cast<long>(height);
    const float scale = 1.0f / static_cast<float>(box);
    acc.assign(width, 0.0f);
    float *sum = acc.data();
    for (long y = 0; y <= radius && y < rows; ++y)
    {
        const float *p = &in[static_cast<size_t>(y) * width];
        for (size_t x = 0; x < width; ++x)
            sum[x] += p[x];
    }
    for (long y = 0; y < rows; ++y)
    {
        float *d = &out[static_cast<size_t>(y) * width];
        for (size_t x = 0; x < width; ++x)
            d[x] = sum[x] * scale;
        if (y - radius >= 0)
        {
            const float *p = &in[static_cast<size_t>(y - radius) * width];
            for (size_t x = 0; x < width; ++x)
                sum[x] -= p[x];
        }
        if (y + radius + 1 < rows)
        {
            const float *p = &in[static_cast<size_t>(y + radius + 1) * width];
            for (size_t x = 0; x < width; ++x)
                sum[x] += p[x];
        }
    }
}

void Transpose(const std::vector<float> &in, std::vector<float> &out, size_t width, size_t height)
{
    constexpr size_t kBlock = 16;
    for (size_t by = 0; by < height; by += kBlock)
        for (size_t bx = 0; bx < width; bx += kBlock)
            for (size_t y = by; y < std::min(by + kBlock, height); ++y)
                for (size_t x = bx; x < std::min(bx + kBlock, width); ++x)
                    out[x * height + y] = in[y * width + x];
}

// 预乘 BGRA 上的可分离高斯卷积；soft 边界模式下输出比输入每边大 3σ。
std::vector<BYTE> BlurPixels(const BYTE *src, size_t width, size_t height, double sigma, size_t pad, size_t &outW,
                             size_t &outH)
{
    outW = width + pad * 2;
    outH = height + pad * 2;
    int boxes[3] = {};
    if (sigma > 0.01)
    {
        // 三次盒式模糊逼近高斯（W3C filter effects 推荐的做法，和浏览器的 feGaussianBlur 一样）：
        // 每次都是滑动窗口求和，开销与 σ 无关。
        const double ideal = std::sqrt(12.0 * sigma * sigma / 3.0 + 1.0);
        int lower = static_cast<int>(std::floor(ideal));
        if (lower % 2 == 0)
            --lower;
        const int upper = lower + 2;
        const double m = std::round((12.0 * sigma * sigma - 3.0 * lower * lower - 12.0 * lower - 9.0) /
                                    (-4.0 * lower - 4.0));
        for (int i = 0; i < 3; ++i)
            boxes[i] = i < m ? lower : upper;
    }
    std::vector<BYTE> result(outW * outH * 4, 0);
    std::vector<float> alpha(outW * outH), plane(outW * outH), turned(outW * outH), temp(outW * outH), acc;
    // alpha 先算，颜色通道要按它收拢。阴影大多是纯黑，全零的颜色通道模糊后还是零，直接跳过。
    for (const int channel : {3, 0, 1, 2})
    {
        std::vector<float> &values = channel == 3 ? alpha : plane;
        std::fill(values.begin(), values.end(), 0.0f);
        BYTE used = 0;
        for (size_t y = 0; y < height; ++y)
        {
            const BYTE *s = src + y * width * 4 + channel;
            float *d = &values[(y + pad) * outW + pad];
            for (size_t x = 0; x < width; ++x)
            {
                used |= s[x * 4];
                d[x] = s[x * 4];
            }
        }
        if (used == 0)
            continue;
        if (sigma > 0.01)
        {
            for (const int box : boxes)
            {
                Transpose(values, turned, outW, outH);
                BoxBlurColumns(turned, temp, acc, outH, outW, box);
                Transpose(temp, turned, outH, outW);
                BoxBlurColumns(turned, values, acc, outW, outH, box);
            }
        }
        for (size_t i = 0; i < values.size(); ++i)
        {
            const float limit = channel == 3 ? 255.0f : std::clamp(alpha[i], 0.0f, 255.0f);
            result[i * 4 + channel] = static_cast<BYTE>(std::round(std::clamp(values[i], 0.0f, limit)));
        }
    }
    return result;
}

class GaussianBlur final : public ComObject<QuartzEffect>
{
  public:
    GaussianBlur()
    {
        output_ = new EffectOutput(this);
    }
    ~GaussianBlur() override
    {
        SetInput(0, nullptr, FALSE);
        output_->Release();
        if (result_)
            CGImageRelease(result_);
    }

    UINT32 STDMETHODCALLTYPE GetPropertyCount() const override
    {
        return 3;
    }
    HRESULT STDMETHODCALLTYPE SetValue(UINT32 index, QUARTZ_PROPERTY_TYPE, const BYTE *data, UINT32 size) override
    {
        if (!data)
            return E_INVALIDARG;
        switch (index)
        {
        case QUARTZ_GAUSSIANBLUR_PROP_STANDARD_DEVIATION:
            if (size != sizeof(float))
                return E_INVALIDARG;
            std::memcpy(&sigma_, data, sizeof(float));
            return S_OK;
        case QUARTZ_GAUSSIANBLUR_PROP_OPTIMIZATION:
        case QUARTZ_GAUSSIANBLUR_PROP_BORDER_MODE: {
            UINT32 value = 0;
            std::memcpy(&value, data, std::min<UINT32>(size, sizeof(value)));
            if (index == QUARTZ_GAUSSIANBLUR_PROP_BORDER_MODE)
                borderMode_ = static_cast<QUARTZ_BORDER_MODE>(value);
            return S_OK;
        }
        default:
            return E_INVALIDARG;
        }
    }
    HRESULT STDMETHODCALLTYPE GetValue(UINT32 index, QUARTZ_PROPERTY_TYPE, BYTE *data, UINT32 size) const override
    {
        if (index == QUARTZ_GAUSSIANBLUR_PROP_STANDARD_DEVIATION && size == sizeof(float))
        {
            std::memcpy(data, &sigma_, sizeof(float));
            return S_OK;
        }
        if (index == QUARTZ_GAUSSIANBLUR_PROP_BORDER_MODE && size >= sizeof(UINT32))
        {
            const UINT32 value = borderMode_;
            std::memcpy(data, &value, sizeof(value));
            return S_OK;
        }
        return E_INVALIDARG;
    }
    void STDMETHODCALLTYPE SetInput(UINT32 index, QuartzImage *input, BOOL) override
    {
        if (index != 0)
            return;
        if (input)
            input->AddRef();
        if (input_)
            input_->Release();
        input_ = input;
    }
    HRESULT STDMETHODCALLTYPE SetInputCount(UINT32 count) override
    {
        return count == 1 ? S_OK : E_INVALIDARG;
    }
    void STDMETHODCALLTYPE GetInput(UINT32 index, QuartzImage **input) const override
    {
        *input = index == 0 ? input_ : nullptr;
        if (*input)
            (*input)->AddRef();
    }
    UINT32 STDMETHODCALLTYPE GetInputCount() const override
    {
        return 1;
    }
    void STDMETHODCALLTYPE GetOutput(QuartzImage **image) const override
    {
        output_->AddRef();
        *image = output_;
    }

    bool Render(CGImageRef *image, QUARTZ_POINT_2F *origin, QUARTZ_SIZE_F *size)
    {
        CgBitmap *bitmap = AsCgBitmap(input_);
        if (!bitmap)
            return false;
        const float scale = bitmap->DpiX() / 96.0f;
        const double sigmaPx = std::max(sigma_, 0.0f) * scale;
        const size_t pad = borderMode_ == QUARTZ_BORDER_MODE_SOFT ? static_cast<size_t>(std::ceil(sigmaPx * 3.0)) : 0;
        if (!result_ || resultBitmap_ != bitmap || resultGeneration_ != bitmap->Generation() || resultSigma_ != sigma_ ||
            resultPad_ != pad)
        {
            if (result_)
            {
                CGImageRelease(result_);
                result_ = nullptr;
            }
            size_t w = 0;
            size_t h = 0;
            std::vector<BYTE> pixels = BlurPixels(bitmap->Pixels(), bitmap->Width(), bitmap->Height(), sigmaPx, pad, w, h);
            CFDataRef data = CFDataCreate(nullptr, pixels.data(), static_cast<CFIndex>(pixels.size()));
            CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
            CFRelease(data);
            result_ = CGImageCreate(w, h, 8, 32, w * 4, SrgbColorSpace(),
                                    static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little,
                                    provider, nullptr, false, kCGRenderingIntentDefault);
            CGDataProviderRelease(provider);
            resultBitmap_ = bitmap;
            resultGeneration_ = bitmap->Generation();
            resultSigma_ = sigma_;
            resultPad_ = pad;
        }
        *image = result_;
        *origin = {-static_cast<FLOAT>(pad) / scale, -static_cast<FLOAT>(pad) / scale};
        *size = {static_cast<FLOAT>(CGImageGetWidth(result_)) / scale,
                 static_cast<FLOAT>(CGImageGetHeight(result_)) * 96.0f / bitmap->DpiY()};
        return result_ != nullptr;
    }

  private:
    QuartzImage *input_ = nullptr;
    EffectOutput *output_ = nullptr;
    float sigma_ = 3.0f;
    QUARTZ_BORDER_MODE borderMode_ = QUARTZ_BORDER_MODE_SOFT;
    CGImageRef result_ = nullptr;
    const CgBitmap *resultBitmap_ = nullptr;
    uint64_t resultGeneration_ = 0;
    float resultSigma_ = -1.0f;
    size_t resultPad_ = 0;
};
} // namespace

HRESULT CreateGaussianBlurEffect(QuartzEffect **out)
{
    return msimeui::apple::com::Hand<QuartzEffect>(new GaussianBlur(), out);
}

bool RenderEffectImage(QuartzImage *image, CGImageRef *result, QUARTZ_POINT_2F *originDips, QUARTZ_SIZE_F *sizeDips)
{
    auto *output = dynamic_cast<EffectOutput *>(image);
    return output && output->Effect()->Render(result, originDips, sizeDips);
}
} // namespace msimeui::apple

HRESULT QuartzCreateFactory(QUARTZ_FACTORY_TYPE, REFIID riid, const QUARTZ_FACTORY_OPTIONS *, void **factory)
{
    if (!factory)
    {
        return E_POINTER;
    }
    auto *created = new msimeui::apple::CgFactory();
    const HRESULT hr = created->QueryInterface(riid, factory);
    created->Release();
    return hr;
}
