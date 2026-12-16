// Windows Imaging Component 在 ImageIO 上的实现。见 ../msime_wic.h 的说明。
#include "imageio_internal.h"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>

#define IMAGEIO_ERR_INSUFFICIENTBUFFER (static_cast<HRESULT>(0x88982F8Cu))
#define IMAGEIO_ERR_CODECNOTHUMBNAIL (static_cast<HRESULT>(0x88982F44u))
#define IMAGEIO_ERR_UNSUPPORTEDVERSION (static_cast<HRESULT>(0x88982F0Bu))

namespace msimeui::apple::imageio
{
using msimeui::apple::com::ComObject;

namespace
{
// ---------------------------------------------------------------------------------------------
// 像素格式
// ---------------------------------------------------------------------------------------------
UINT BytesPerPixel(REFWICPixelFormatGUID format)
{
    if (format == ImageIOPixelFormat32bppBGRA || format == ImageIOPixelFormat32bppPBGRA ||
        format == ImageIOPixelFormat32bppRGBA || format == ImageIOPixelFormat32bppPRGBA ||
        format == ImageIOPixelFormat32bppBGR)
    {
        return 4;
    }
    if (format == ImageIOPixelFormat24bppBGR || format == ImageIOPixelFormat24bppRGB)
    {
        return 3;
    }
    if (format == ImageIOPixelFormat8bppGray || format == ImageIOPixelFormat8bppIndexed)
    {
        return 1;
    }
    return 0;
}

bool IsConvertibleTarget(REFWICPixelFormatGUID format)
{
    return format == ImageIOPixelFormat32bppBGRA || format == ImageIOPixelFormat32bppPBGRA ||
           format == ImageIOPixelFormat32bppRGBA || format == ImageIOPixelFormat32bppPRGBA;
}

bool IsPremultiplied(REFWICPixelFormatGUID format)
{
    return format == ImageIOPixelFormat32bppPBGRA || format == ImageIOPixelFormat32bppPRGBA;
}

inline std::uint8_t Premultiply(std::uint8_t c, std::uint8_t a)
{
    return static_cast<std::uint8_t>((static_cast<unsigned>(c) * a + 127u) / 255u);
}

inline std::uint8_t Unpremultiply(std::uint8_t c, std::uint8_t a)
{
    if (a == 0)
    {
        return 0;
    }
    return static_cast<std::uint8_t>(std::min(255u, (static_cast<unsigned>(c) * 255u + a / 2u) / a));
}

// 一块连续像素：stride = width * bpp。
struct Pixels
{
    UINT width = 0;
    UINT height = 0;
    GUID format = ImageIOPixelFormat32bppBGRA;
    double dpiX = 96.0;
    double dpiY = 96.0;
    std::vector<std::uint8_t> bytes;

    UINT Stride() const
    {
        return width * BytesPerPixel(format);
    }
};

HRESULT CopyOut(const Pixels &pixels, const ImageIORect *rect, UINT stride, UINT bufferSize, BYTE *buffer)
{
    if (!buffer)
    {
        return E_INVALIDARG;
    }
    ImageIORect r = {0, 0, static_cast<INT>(pixels.width), static_cast<INT>(pixels.height)};
    if (rect)
    {
        r = *rect;
    }
    if (r.X < 0 || r.Y < 0 || r.Width < 0 || r.Height < 0 || static_cast<UINT>(r.X + r.Width) > pixels.width ||
        static_cast<UINT>(r.Y + r.Height) > pixels.height)
    {
        return E_INVALIDARG;
    }
    if (r.Width == 0 || r.Height == 0)
    {
        return S_OK;
    }
    const UINT bpp = BytesPerPixel(pixels.format);
    const size_t rowBytes = static_cast<size_t>(r.Width) * bpp;
    if (stride < rowBytes)
    {
        return E_INVALIDARG;
    }
    if (static_cast<size_t>(bufferSize) < static_cast<size_t>(stride) * (r.Height - 1) + rowBytes)
    {
        return IMAGEIO_ERR_INSUFFICIENTBUFFER;
    }
    const UINT sourceStride = pixels.Stride();
    for (INT row = 0; row < r.Height; ++row)
    {
        std::memcpy(buffer + static_cast<size_t>(row) * stride,
                    pixels.bytes.data() + static_cast<size_t>(r.Y + row) * sourceStride + static_cast<size_t>(r.X) * bpp,
                    rowBytes);
    }
    return S_OK;
}

// 任意来源 → 目标 32bpp 格式。
HRESULT Convert(const Pixels &source, REFWICPixelFormatGUID target, Pixels &out)
{
    if (!IsConvertibleTarget(target))
    {
        return IMAGEIO_ERR_UNSUPPORTEDPIXELFORMAT;
    }
    const size_t count = static_cast<size_t>(source.width) * source.height;
    out.width = source.width;
    out.height = source.height;
    out.format = target;
    out.dpiX = source.dpiX;
    out.dpiY = source.dpiY;
    out.bytes.resize(count * 4);
    // 1. 统一成 BGRA + 是否预乘
    bool premultiplied = false;
    const std::uint8_t *s = source.bytes.data();
    std::uint8_t *d = out.bytes.data();
    const GUID &f = source.format;
    if (f == ImageIOPixelFormat32bppBGRA || f == ImageIOPixelFormat32bppPBGRA)
    {
        std::memcpy(d, s, count * 4);
        premultiplied = f == ImageIOPixelFormat32bppPBGRA;
    }
    else if (f == ImageIOPixelFormat32bppRGBA || f == ImageIOPixelFormat32bppPRGBA)
    {
        for (size_t i = 0; i < count; ++i)
        {
            d[i * 4] = s[i * 4 + 2];
            d[i * 4 + 1] = s[i * 4 + 1];
            d[i * 4 + 2] = s[i * 4];
            d[i * 4 + 3] = s[i * 4 + 3];
        }
        premultiplied = f == ImageIOPixelFormat32bppPRGBA;
    }
    else if (f == ImageIOPixelFormat32bppBGR)
    {
        for (size_t i = 0; i < count; ++i)
        {
            std::memcpy(d + i * 4, s + i * 4, 3);
            d[i * 4 + 3] = 255;
        }
    }
    else if (f == ImageIOPixelFormat24bppBGR || f == ImageIOPixelFormat24bppRGB)
    {
        const bool rgb = f == ImageIOPixelFormat24bppRGB;
        for (size_t i = 0; i < count; ++i)
        {
            d[i * 4] = s[i * 3 + (rgb ? 2 : 0)];
            d[i * 4 + 1] = s[i * 3 + 1];
            d[i * 4 + 2] = s[i * 3 + (rgb ? 0 : 2)];
            d[i * 4 + 3] = 255;
        }
    }
    else if (f == ImageIOPixelFormat8bppGray)
    {
        for (size_t i = 0; i < count; ++i)
        {
            d[i * 4] = d[i * 4 + 1] = d[i * 4 + 2] = s[i];
            d[i * 4 + 3] = 255;
        }
    }
    else
    {
        return IMAGEIO_ERR_UNSUPPORTEDPIXELFORMAT;
    }
    // 2. 预乘状态
    const bool wantPremultiplied = IsPremultiplied(target);
    if (wantPremultiplied != premultiplied)
    {
        for (size_t i = 0; i < count; ++i)
        {
            std::uint8_t *p = d + i * 4;
            const std::uint8_t a = p[3];
            if (a == 255)
            {
                continue;
            }
            for (int c = 0; c < 3; ++c)
            {
                p[c] = wantPremultiplied ? Premultiply(p[c], a) : Unpremultiply(p[c], a);
            }
        }
    }
    // 3. 通道顺序
    if (target == ImageIOPixelFormat32bppRGBA || target == ImageIOPixelFormat32bppPRGBA)
    {
        for (size_t i = 0; i < count; ++i)
        {
            std::swap(d[i * 4], d[i * 4 + 2]);
        }
    }
    return S_OK;
}

// 读出任意 ImageIOBitmapSource 的全部像素（保持它自己的格式）。
HRESULT ReadSource(ImageIOBitmapSource *source, Pixels &out)
{
    if (!source)
    {
        return E_INVALIDARG;
    }
    UINT width = 0;
    UINT height = 0;
    GUID format = {};
    HRESULT hr = source->GetSize(&width, &height);
    if (SUCCEEDED(hr))
    {
        hr = source->GetPixelFormat(&format);
    }
    if (FAILED(hr))
    {
        return hr;
    }
    const UINT bpp = BytesPerPixel(format);
    if (bpp == 0)
    {
        return IMAGEIO_ERR_UNSUPPORTEDPIXELFORMAT;
    }
    out.width = width;
    out.height = height;
    out.format = format;
    source->GetResolution(&out.dpiX, &out.dpiY);
    out.bytes.assign(static_cast<size_t>(width) * height * bpp, 0);
    if (width == 0 || height == 0)
    {
        return S_OK;
    }
    return source->CopyPixels(nullptr, width * bpp, static_cast<UINT>(out.bytes.size()), out.bytes.data());
}

// ---------------------------------------------------------------------------------------------
// CGImage → 非预乘 BGRA
// ---------------------------------------------------------------------------------------------
bool CGImageToBgra(CGImageRef image, Pixels &out)
{
    const size_t width = CGImageGetWidth(image);
    const size_t height = CGImageGetHeight(image);
    if (width == 0 || height == 0)
    {
        return false;
    }
    out.width = static_cast<UINT>(width);
    out.height = static_cast<UINT>(height);
    out.format = ImageIOPixelFormat32bppBGRA;
    out.bytes.assign(width * height * 4, 0);

    const size_t bpc = CGImageGetBitsPerComponent(image);
    const size_t bppBits = CGImageGetBitsPerPixel(image);
    const size_t rowBytes = CGImageGetBytesPerRow(image);
    const CGImageAlphaInfo alpha = CGImageGetAlphaInfo(image);
    const CGBitmapInfo info = CGImageGetBitmapInfo(image);
    const CGBitmapInfo order = info & kCGBitmapByteOrderMask;
    CGColorSpaceRef space = CGImageGetColorSpace(image);
    const CGColorSpaceModel model = space ? CGColorSpaceGetModel(space) : kCGColorSpaceModelUnknown;
    const bool floatComponents = (info & kCGBitmapFloatComponents) != 0;

    // 原样读取像素（ImageIO 不做色彩管理）：8 位分量的 RGB / 灰度 / 调色板。
    bool raw = bpc == 8 && !floatComponents &&
               ((model == kCGColorSpaceModelRGB && (bppBits == 24 || bppBits == 32)) ||
                (model == kCGColorSpaceModelMonochrome && (bppBits == 8 || bppBits == 16)) ||
                (model == kCGColorSpaceModelIndexed && bppBits == 8)) &&
               (order == kCGBitmapByteOrderDefault || order == kCGBitmapByteOrder32Big ||
                (order == kCGBitmapByteOrder32Little && bppBits == 32) ||
                (order == kCGBitmapByteOrder16Little && bppBits == 16));
    std::vector<std::uint8_t> table;
    if (raw && model == kCGColorSpaceModelIndexed)
    {
        CGColorSpaceRef base = CGColorSpaceGetBaseColorSpace(space);
        const size_t entries = CGColorSpaceGetColorTableCount(space);
        if (!base || CGColorSpaceGetModel(base) != kCGColorSpaceModelRGB || entries == 0)
        {
            raw = false;
        }
        else
        {
            table.resize(entries * 3);
            CGColorSpaceGetColorTable(space, table.data());
        }
    }
    if (raw)
    {
        CGDataProviderRef provider = CGImageGetDataProvider(image);
        CFDataRef data = provider ? CGDataProviderCopyData(provider) : nullptr;
        if (data && static_cast<size_t>(CFDataGetLength(data)) >= rowBytes * (height - 1) + width * (bppBits / 8))
        {
            const std::uint8_t *base = CFDataGetBytePtr(data);
            const bool alphaFirst = alpha == kCGImageAlphaFirst || alpha == kCGImageAlphaPremultipliedFirst ||
                                    alpha == kCGImageAlphaNoneSkipFirst;
            const bool hasAlpha = alpha != kCGImageAlphaNone && alpha != kCGImageAlphaNoneSkipFirst &&
                                  alpha != kCGImageAlphaNoneSkipLast;
            const bool premultiplied =
                alpha == kCGImageAlphaPremultipliedFirst || alpha == kCGImageAlphaPremultipliedLast;
            const bool little = order == kCGBitmapByteOrder32Little || order == kCGBitmapByteOrder16Little;
            for (size_t y = 0; y < height; ++y)
            {
                const std::uint8_t *row = base + y * rowBytes;
                std::uint8_t *dst = out.bytes.data() + y * width * 4;
                for (size_t x = 0; x < width; ++x, dst += 4)
                {
                    std::uint8_t r = 0, g = 0, b = 0, a = 255;
                    if (model == kCGColorSpaceModelRGB && bppBits == 32)
                    {
                        std::uint8_t p[4];
                        std::memcpy(p, row + x * 4, 4);
                        if (little)
                        {
                            std::swap(p[0], p[3]);
                            std::swap(p[1], p[2]);
                        }
                        if (alphaFirst)
                        {
                            a = p[0], r = p[1], g = p[2], b = p[3];
                        }
                        else
                        {
                            r = p[0], g = p[1], b = p[2], a = p[3];
                        }
                        if (!hasAlpha)
                        {
                            a = 255;
                        }
                    }
                    else if (model == kCGColorSpaceModelRGB)
                    {
                        r = row[x * 3], g = row[x * 3 + 1], b = row[x * 3 + 2];
                    }
                    else if (model == kCGColorSpaceModelMonochrome && bppBits == 8)
                    {
                        r = g = b = row[x];
                    }
                    else if (model == kCGColorSpaceModelMonochrome)
                    {
                        std::uint8_t p[2] = {row[x * 2], row[x * 2 + 1]};
                        if (little)
                        {
                            std::swap(p[0], p[1]);
                        }
                        if (alphaFirst)
                        {
                            a = p[0], r = g = b = p[1];
                        }
                        else
                        {
                            r = g = b = p[0], a = p[1];
                        }
                        if (!hasAlpha)
                        {
                            a = 255;
                        }
                    }
                    else
                    {
                        const size_t index = std::min<size_t>(row[x], table.size() / 3 - 1);
                        r = table[index * 3], g = table[index * 3 + 1], b = table[index * 3 + 2];
                    }
                    if (premultiplied && a != 255)
                    {
                        r = Unpremultiply(r, a);
                        g = Unpremultiply(g, a);
                        b = Unpremultiply(b, a);
                    }
                    dst[0] = b;
                    dst[1] = g;
                    dst[2] = r;
                    dst[3] = a;
                }
            }
            CFRelease(data);
            return true;
        }
        if (data)
        {
            CFRelease(data);
        }
    }

    // 其他格式（16 位、CMYK、浮点……）：画进 sRGB 位图再取出。
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context =
        CGBitmapContextCreate(out.bytes.data(), width, height, 8, width * 4, srgb,
                              static_cast<CGBitmapInfo>(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little);
    CGColorSpaceRelease(srgb);
    if (!context)
    {
        return false;
    }
    CGContextSetBlendMode(context, kCGBlendModeCopy);
    CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
    CGContextRelease(context);
    for (size_t i = 0; i < width * height; ++i)
    {
        std::uint8_t *p = out.bytes.data() + i * 4;
        if (p[3] != 255)
        {
            p[0] = Unpremultiply(p[0], p[3]);
            p[1] = Unpremultiply(p[1], p[3]);
            p[2] = Unpremultiply(p[2], p[3]);
        }
    }
    return true;
}

double DictNumber(CFDictionaryRef dict, CFStringRef key, double fallback)
{
    if (!dict)
    {
        return fallback;
    }
    CFNumberRef number = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, key));
    double value = 0.0;
    if (number && CFGetTypeID(number) == CFNumberGetTypeID() && CFNumberGetValue(number, kCFNumberDoubleType, &value) &&
        value > 0.0)
    {
        return value;
    }
    return fallback;
}

// ---------------------------------------------------------------------------------------------
// 位图源
// ---------------------------------------------------------------------------------------------
// 已经解好的一块像素作为 ImageIOBitmapSource（帧、转换器、缩放器、裁剪器共用）。
template <class Interface>
class PixelSource : public ComObject<Interface>
{
  public:
    HRESULT STDMETHODCALLTYPE GetSize(UINT *width, UINT *height) override
    {
        if (!ready_)
        {
            return IMAGEIO_ERR_NOTINITIALIZED;
        }
        if (!width || !height)
        {
            return E_INVALIDARG;
        }
        *width = pixels_.width;
        *height = pixels_.height;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelFormat(ImageIOPixelFormatGUID *format) override
    {
        if (!ready_)
        {
            return IMAGEIO_ERR_NOTINITIALIZED;
        }
        if (!format)
        {
            return E_INVALIDARG;
        }
        *format = pixels_.format;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetResolution(double *dpiX, double *dpiY) override
    {
        if (!ready_)
        {
            return IMAGEIO_ERR_NOTINITIALIZED;
        }
        if (!dpiX || !dpiY)
        {
            return E_INVALIDARG;
        }
        *dpiX = pixels_.dpiX;
        *dpiY = pixels_.dpiY;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CopyPalette(ImageIOPalette *) override
    {
        return IMAGEIO_ERR_UNSUPPORTEDOPERATION;
    }
    HRESULT STDMETHODCALLTYPE CopyPixels(const ImageIORect *rect, UINT stride, UINT bufferSize, BYTE *buffer) override
    {
        if (!ready_)
        {
            return IMAGEIO_ERR_NOTINITIALIZED;
        }
        return CopyOut(pixels_, rect, stride, bufferSize, buffer);
    }

  protected:
    void SetPixels(Pixels pixels)
    {
        pixels_ = std::move(pixels);
        ready_ = true;
    }
    Pixels pixels_;
    bool ready_ = false;
};

// ---- 元数据 --------------------------------------------------------------------------------
class MetadataReader final : public ComObject<ImageIOMetadataQueryReader>
{
  public:
    struct Entry
    {
        std::wstring name;
        VARTYPE vt = VT_EMPTY;
        std::uint32_t number = 0;
        std::vector<std::uint8_t> bytes;
    };

    MetadataReader(GUID container, std::vector<Entry> entries) : container_(container), entries_(std::move(entries))
    {
    }

    HRESULT STDMETHODCALLTYPE GetContainerFormat(GUID *containerFormat) override
    {
        if (!containerFormat)
        {
            return E_INVALIDARG;
        }
        *containerFormat = container_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLocation(UINT maxLength, WCHAR *buffer, UINT *actualLength) override
    {
        if (actualLength)
        {
            *actualLength = 2;
        }
        if (buffer && maxLength >= 2)
        {
            buffer[0] = L'/';
            buffer[1] = 0;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetadataByName(const WCHAR *name, PROPVARIANT *value) override
    {
        if (!name)
        {
            return E_INVALIDARG;
        }
        for (const Entry &entry : entries_)
        {
            if (entry.name != name)
            {
                continue;
            }
            if (!value)
            {
                return S_OK;
            }
            PropVariantInit(value);
            value->vt = entry.vt;
            switch (entry.vt)
            {
            case VT_UI1:
                value->bVal = static_cast<UCHAR>(entry.number);
                break;
            case VT_UI2:
                value->uiVal = static_cast<USHORT>(entry.number);
                break;
            case VT_UI4:
                value->ulVal = entry.number;
                break;
            case VT_BOOL:
                value->boolVal = entry.number ? VARIANT_TRUE : VARIANT_FALSE;
                break;
            case VT_UI1 | VT_VECTOR:
                value->caub.cElems = static_cast<ULONG>(entry.bytes.size());
                value->caub.pElems = static_cast<UCHAR *>(CoTaskMemAlloc(entry.bytes.size()));
                if (!entry.bytes.empty())
                {
                    std::memcpy(value->caub.pElems, entry.bytes.data(), entry.bytes.size());
                }
                break;
            default:
                break;
            }
            return S_OK;
        }
        return IMAGEIO_ERR_PROPERTYNOTFOUND;
    }

  private:
    GUID container_;
    std::vector<Entry> entries_;
};

MetadataReader::Entry Number(const wchar_t *name, VARTYPE vt, std::uint32_t value)
{
    MetadataReader::Entry entry;
    entry.name = name;
    entry.vt = vt;
    entry.number = value;
    return entry;
}

MetadataReader::Entry Bytes(const wchar_t *name, std::vector<std::uint8_t> bytes)
{
    MetadataReader::Entry entry;
    entry.name = name;
    entry.vt = static_cast<VARTYPE>(VT_UI1 | VT_VECTOR);
    entry.bytes = std::move(bytes);
    return entry;
}

// ---- 解码器 --------------------------------------------------------------------------------
class FrameDecode final : public PixelSource<ImageIOBitmapFrameDecode>
{
  public:
    FrameDecode(Pixels pixels, GUID container, std::vector<MetadataReader::Entry> metadata)
        : container_(container), metadata_(std::move(metadata))
    {
        SetPixels(std::move(pixels));
    }

    HRESULT STDMETHODCALLTYPE GetMetadataQueryReader(ImageIOMetadataQueryReader **reader) override
    {
        if (!reader)
        {
            return E_INVALIDARG;
        }
        *reader = new MetadataReader(container_, metadata_);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetColorContexts(UINT, ImageIOColorContext **, UINT *actualCount) override
    {
        if (actualCount)
        {
            *actualCount = 0;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetThumbnail(ImageIOBitmapSource **) override
    {
        return IMAGEIO_ERR_CODECNOTHUMBNAIL;
    }

  private:
    GUID container_;
    std::vector<MetadataReader::Entry> metadata_;
};

constexpr std::uint8_t kPngSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

std::uint32_t ReadBE32(const std::uint8_t *p)
{
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

// ImageIO 的 PNG 解码器不认 APNG：只有默认图像一帧。把 acTL / fcTL / fdAT 去掉，ImageIO 看到的就是一张普通 PNG。
std::vector<std::uint8_t> StripApngChunks(const std::uint8_t *data, size_t size)
{
    std::vector<std::uint8_t> out(data, data + 8);
    size_t pos = 8;
    while (pos + 12 <= size)
    {
        const std::uint32_t length = ReadBE32(data + pos);
        if (length > size - pos - 12)
        {
            break;
        }
        const std::uint8_t *type = data + pos + 4;
        const bool animation = std::memcmp(type, "acTL", 4) == 0 || std::memcmp(type, "fcTL", 4) == 0 ||
                               std::memcmp(type, "fdAT", 4) == 0;
        if (!animation)
        {
            out.insert(out.end(), data + pos, data + pos + 12 + length);
        }
        pos += 12 + static_cast<size_t>(length);
        if (std::memcmp(type, "IEND", 4) == 0)
        {
            break;
        }
    }
    if (pos < size && out.size() <= 8)
    {
        out.assign(data, data + size);
    }
    return out;
}

GUID ContainerFromType(CFStringRef type)
{
    struct Map
    {
        const char *uti;
        GUID guid;
    };
    static const Map kMap[] = {
        {"public.png", ImageIOContainerFormatPng},          {"public.jpeg", ImageIOContainerFormatJpeg},
        {"com.compuserve.gif", ImageIOContainerFormatGif},  {"com.microsoft.bmp", ImageIOContainerFormatBmp},
        {"public.tiff", ImageIOContainerFormatTiff},        {"org.webmproject.webp", ImageIOContainerFormatWebp},
        {"public.heic", ImageIOContainerFormatHeif},        {"public.heif", ImageIOContainerFormatHeif},
        {"com.microsoft.ico", ImageIOContainerFormatIco},
    };
    char buffer[128] = {};
    if (type && CFStringGetCString(type, buffer, sizeof(buffer), kCFStringEncodingUTF8))
    {
        for (const Map &entry : kMap)
        {
            if (std::strcmp(entry.uti, buffer) == 0)
            {
                return entry.guid;
            }
        }
    }
    return GUID{};
}

class BitmapDecoder final : public ComObject<ImageIOBitmapDecoder>
{
  public:
    static HRESULT Create(const std::uint8_t *data, size_t size, ImageIOBitmapDecoder **out)
    {
        if (!out)
        {
            return E_INVALIDARG;
        }
        *out = nullptr;
        if (!data || size == 0)
        {
            return IMAGEIO_ERR_COMPONENTNOTFOUND;
        }
        std::unique_ptr<BitmapDecoder, void (*)(BitmapDecoder *)> decoder(new BitmapDecoder(),
                                                                         [](BitmapDecoder *d) { d->Release(); });
        if (IsGif(data, size))
        {
            decoder->container_ = ImageIOContainerFormatGif;
            if (!DecodeGif(data, size, decoder->gif_))
            {
                return IMAGEIO_ERR_BADIMAGE;
            }
            *out = decoder.release();
            return S_OK;
        }
        const bool png = size >= 8 && std::memcmp(data, kPngSignature, 8) == 0;
        CFDataRef cfData = nullptr;
        if (png)
        {
            const std::vector<std::uint8_t> stripped = StripApngChunks(data, size);
            cfData = CFDataCreate(kCFAllocatorDefault, stripped.data(), static_cast<CFIndex>(stripped.size()));
        }
        else
        {
            cfData = CFDataCreate(kCFAllocatorDefault, data, static_cast<CFIndex>(size));
        }
        if (!cfData)
        {
            return E_OUTOFMEMORY;
        }
        const void *keys[] = {kCGImageSourceShouldCache};
        const void *values[] = {kCFBooleanFalse};
        CFDictionaryRef options = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1,
                                                     &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        decoder->source_ = CGImageSourceCreateWithData(cfData, options);
        CFRelease(options);
        CFRelease(cfData);
        if (!decoder->source_ || CGImageSourceGetStatus(decoder->source_) != kCGImageStatusComplete ||
            CGImageSourceGetCount(decoder->source_) == 0)
        {
            return IMAGEIO_ERR_COMPONENTNOTFOUND;
        }
        decoder->container_ = ContainerFromType(CGImageSourceGetType(decoder->source_));
        decoder->frameCount_ = png ? 1 : static_cast<UINT>(CGImageSourceGetCount(decoder->source_));
        *out = decoder.release();
        return S_OK;
    }

    ~BitmapDecoder() override
    {
        if (source_)
        {
            CFRelease(source_);
        }
    }

    HRESULT STDMETHODCALLTYPE GetContainerFormat(GUID *containerFormat) override
    {
        if (!containerFormat)
        {
            return E_INVALIDARG;
        }
        *containerFormat = container_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetadataQueryReader(ImageIOMetadataQueryReader **reader) override
    {
        if (!reader)
        {
            return E_INVALIDARG;
        }
        std::vector<MetadataReader::Entry> entries;
        if (container_ == ImageIOContainerFormatGif)
        {
            entries.push_back(Number(L"/logscrdesc/Width", VT_UI2, gif_.width));
            entries.push_back(Number(L"/logscrdesc/Height", VT_UI2, gif_.height));
            if (gif_.hasApplication)
            {
                entries.push_back(Bytes(L"/appext/application", gif_.application));
                entries.push_back(Bytes(L"/appext/data", gif_.applicationData));
            }
        }
        *reader = new MetadataReader(container_, std::move(entries));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFrameCount(UINT *count) override
    {
        if (!count)
        {
            return E_INVALIDARG;
        }
        *count = container_ == ImageIOContainerFormatGif ? static_cast<UINT>(gif_.frames.size()) : frameCount_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFrame(UINT index, ImageIOBitmapFrameDecode **frame) override
    {
        if (!frame)
        {
            return E_INVALIDARG;
        }
        *frame = nullptr;
        if (container_ == ImageIOContainerFormatGif)
        {
            if (index >= gif_.frames.size())
            {
                return IMAGEIO_ERR_FRAMEMISSING;
            }
            const GifFrame &source = gif_.frames[index];
            Pixels pixels;
            pixels.width = source.width;
            pixels.height = source.height;
            pixels.format = ImageIOPixelFormat32bppBGRA;
            pixels.bytes = source.bgra;
            std::vector<MetadataReader::Entry> entries;
            entries.push_back(Number(L"/imgdesc/Left", VT_UI2, source.left));
            entries.push_back(Number(L"/imgdesc/Top", VT_UI2, source.top));
            entries.push_back(Number(L"/imgdesc/Width", VT_UI2, source.width));
            entries.push_back(Number(L"/imgdesc/Height", VT_UI2, source.height));
            if (source.hasControl)
            {
                entries.push_back(Number(L"/grctlext/Delay", VT_UI2, source.delay));
                entries.push_back(Number(L"/grctlext/Disposal", VT_UI1, source.disposal));
                entries.push_back(Number(L"/grctlext/TransparencyFlag", VT_BOOL, source.transparencyFlag ? 1 : 0));
                entries.push_back(Number(L"/grctlext/TransparentColorIndex", VT_UI1, source.transparentIndex));
            }
            *frame = new FrameDecode(std::move(pixels), container_, std::move(entries));
            return S_OK;
        }
        if (index >= frameCount_)
        {
            return IMAGEIO_ERR_FRAMEMISSING;
        }
        CGImageRef image = CGImageSourceCreateImageAtIndex(source_, index, nullptr);
        if (!image)
        {
            return IMAGEIO_ERR_BADIMAGE;
        }
        Pixels pixels;
        const bool ok = CGImageToBgra(image, pixels);
        CGImageRelease(image);
        if (!ok)
        {
            return IMAGEIO_ERR_BADIMAGE;
        }
        CFDictionaryRef properties = CGImageSourceCopyPropertiesAtIndex(source_, index, nullptr);
        pixels.dpiX = DictNumber(properties, kCGImagePropertyDPIWidth, 96.0);
        pixels.dpiY = DictNumber(properties, kCGImagePropertyDPIHeight, 96.0);
        if (properties)
        {
            CFRelease(properties);
        }
        *frame = new FrameDecode(std::move(pixels), container_, {});
        return S_OK;
    }

  private:
    BitmapDecoder() = default;

    GUID container_ = {};
    CGImageSourceRef source_ = nullptr;
    UINT frameCount_ = 0;
    GifImage gif_;
};

// ---- 转换器 / 缩放器 / 裁剪器 ----------------------------------------------------------------
class FormatConverter final : public PixelSource<ImageIOFormatConverter>
{
  public:
    HRESULT STDMETHODCALLTYPE Initialize(ImageIOBitmapSource *source, REFWICPixelFormatGUID dstFormat,
                                         ImageIOBitmapDitherType, ImageIOPalette *, double,
                                         ImageIOBitmapPaletteType) override
    {
        if (!source)
        {
            return E_INVALIDARG;
        }
        if (ready_)
        {
            return IMAGEIO_ERR_WRONGSTATE;
        }
        Pixels input;
        HRESULT hr = ReadSource(source, input);
        if (FAILED(hr))
        {
            return hr;
        }
        Pixels output;
        if (input.format == dstFormat)
        {
            output = std::move(input);
        }
        else if (FAILED(hr = Convert(input, dstFormat, output)))
        {
            return hr;
        }
        SetPixels(std::move(output));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CanConvert(REFWICPixelFormatGUID srcPixelFormat, REFWICPixelFormatGUID dstPixelFormat,
                                         BOOL *canConvert) override
    {
        if (!canConvert)
        {
            return E_INVALIDARG;
        }
        *canConvert = (srcPixelFormat == dstPixelFormat ||
                       (BytesPerPixel(srcPixelFormat) != 0 && srcPixelFormat != ImageIOPixelFormat8bppIndexed &&
                        IsConvertibleTarget(dstPixelFormat)))
                          ? TRUE
                          : FALSE;
        return S_OK;
    }
};

// 在预乘的 BGRA 上缩放：缩小用面积平均（Fant 的效果），放大用双线性，NearestNeighbor 取最近点。
Pixels Resample(const Pixels &premultiplied, UINT width, UINT height, ImageIOBitmapInterpolationMode mode)
{
    Pixels out;
    out.width = width;
    out.height = height;
    out.format = premultiplied.format;
    out.dpiX = premultiplied.dpiX;
    out.dpiY = premultiplied.dpiY;
    out.bytes.assign(static_cast<size_t>(width) * height * 4, 0);
    const UINT sw = premultiplied.width;
    const UINT sh = premultiplied.height;
    const std::uint8_t *src = premultiplied.bytes.data();
    const double scaleX = static_cast<double>(sw) / width;
    const double scaleY = static_cast<double>(sh) / height;
    for (UINT y = 0; y < height; ++y)
    {
        for (UINT x = 0; x < width; ++x)
        {
            std::uint8_t *dst = out.bytes.data() + (static_cast<size_t>(y) * width + x) * 4;
            if (mode == ImageIOBitmapInterpolationModeNearestNeighbor)
            {
                const UINT sx = std::min<UINT>(static_cast<UINT>((x + 0.5) * scaleX), sw - 1);
                const UINT sy = std::min<UINT>(static_cast<UINT>((y + 0.5) * scaleY), sh - 1);
                std::memcpy(dst, src + (static_cast<size_t>(sy) * sw + sx) * 4, 4);
                continue;
            }
            const bool downX = scaleX > 1.0;
            const bool downY = scaleY > 1.0;
            if (downX || downY)
            {
                // 面积平均：源上 [x0,x1)×[y0,y1) 的覆盖加权
                const double x0 = x * scaleX;
                const double x1 = downX ? (x + 1) * scaleX : x0 + 1.0;
                const double y0 = y * scaleY;
                const double y1 = downY ? (y + 1) * scaleY : y0 + 1.0;
                double sum[4] = {0, 0, 0, 0};
                double total = 0.0;
                for (UINT sy = static_cast<UINT>(y0); sy < std::min<double>(std::ceil(y1), sh); ++sy)
                {
                    const double wy = std::min<double>(sy + 1, y1) - std::max<double>(sy, y0);
                    if (wy <= 0)
                    {
                        continue;
                    }
                    for (UINT sx = static_cast<UINT>(x0); sx < std::min<double>(std::ceil(x1), sw); ++sx)
                    {
                        const double wx = std::min<double>(sx + 1, x1) - std::max<double>(sx, x0);
                        if (wx <= 0)
                        {
                            continue;
                        }
                        const double w = wx * wy;
                        const std::uint8_t *p = src + (static_cast<size_t>(sy) * sw + sx) * 4;
                        for (int c = 0; c < 4; ++c)
                        {
                            sum[c] += p[c] * w;
                        }
                        total += w;
                    }
                }
                for (int c = 0; c < 4; ++c)
                {
                    dst[c] = static_cast<std::uint8_t>(
                        std::clamp(total > 0 ? std::lround(sum[c] / total) : 0L, 0L, 255L));
                }
                continue;
            }
            // 双线性
            const double fx = std::clamp((x + 0.5) * scaleX - 0.5, 0.0, static_cast<double>(sw - 1));
            const double fy = std::clamp((y + 0.5) * scaleY - 0.5, 0.0, static_cast<double>(sh - 1));
            const UINT ix = static_cast<UINT>(fx);
            const UINT iy = static_cast<UINT>(fy);
            const UINT ix1 = std::min(ix + 1, sw - 1);
            const UINT iy1 = std::min(iy + 1, sh - 1);
            const double tx = fx - ix;
            const double ty = fy - iy;
            const std::uint8_t *p00 = src + (static_cast<size_t>(iy) * sw + ix) * 4;
            const std::uint8_t *p10 = src + (static_cast<size_t>(iy) * sw + ix1) * 4;
            const std::uint8_t *p01 = src + (static_cast<size_t>(iy1) * sw + ix) * 4;
            const std::uint8_t *p11 = src + (static_cast<size_t>(iy1) * sw + ix1) * 4;
            for (int c = 0; c < 4; ++c)
            {
                const double v = (p00[c] * (1 - tx) + p10[c] * tx) * (1 - ty) + (p01[c] * (1 - tx) + p11[c] * tx) * ty;
                dst[c] = static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L));
            }
        }
    }
    return out;
}

class BitmapScaler final : public PixelSource<ImageIOBitmapScaler>
{
  public:
    HRESULT STDMETHODCALLTYPE Initialize(ImageIOBitmapSource *source, UINT width, UINT height,
                                         ImageIOBitmapInterpolationMode mode) override
    {
        if (!source || width == 0 || height == 0)
        {
            return E_INVALIDARG;
        }
        if (ready_)
        {
            return IMAGEIO_ERR_WRONGSTATE;
        }
        Pixels input;
        HRESULT hr = ReadSource(source, input);
        if (FAILED(hr))
        {
            return hr;
        }
        if (input.width == width && input.height == height)
        {
            SetPixels(std::move(input));
            return S_OK;
        }
        if (input.width == 0 || input.height == 0)
        {
            return E_INVALIDARG;
        }
        // ImageIO 的缩放器输出和输入同样的像素格式。
        const GUID original = input.format;
        Pixels premultiplied;
        if (original == ImageIOPixelFormat32bppPBGRA)
        {
            premultiplied = std::move(input);
        }
        else if (FAILED(hr = Convert(input, ImageIOPixelFormat32bppPBGRA, premultiplied)))
        {
            return hr;
        }
        Pixels scaled = Resample(premultiplied, width, height, mode);
        if (original != ImageIOPixelFormat32bppPBGRA && IsConvertibleTarget(original))
        {
            Pixels converted;
            Convert(scaled, original, converted);
            scaled = std::move(converted);
        }
        SetPixels(std::move(scaled));
        return S_OK;
    }
};

class BitmapClipper final : public PixelSource<ImageIOBitmapClipper>
{
  public:
    HRESULT STDMETHODCALLTYPE Initialize(ImageIOBitmapSource *source, const ImageIORect *rect) override
    {
        if (!source || !rect)
        {
            return E_INVALIDARG;
        }
        Pixels input;
        HRESULT hr = ReadSource(source, input);
        if (FAILED(hr))
        {
            return hr;
        }
        Pixels out;
        out.width = static_cast<UINT>(std::max(rect->Width, 0));
        out.height = static_cast<UINT>(std::max(rect->Height, 0));
        out.format = input.format;
        out.dpiX = input.dpiX;
        out.dpiY = input.dpiY;
        out.bytes.resize(static_cast<size_t>(out.Stride()) * out.height);
        if (out.width > 0 && out.height > 0 &&
            FAILED(hr = CopyOut(input, rect, out.Stride(), static_cast<UINT>(out.bytes.size()), out.bytes.data())))
        {
            return hr;
        }
        SetPixels(std::move(out));
        return S_OK;
    }
};

// ---- ImageIOBitmap ------------------------------------------------------------------------------
class Bitmap;

class BitmapLock final : public ComObject<ImageIOBitmapLock>
{
  public:
    BitmapLock(ImageIOBitmap *owner, UINT width, UINT height, UINT stride, BYTE *data, UINT size, GUID format)
        : owner_(owner), width_(width), height_(height), stride_(stride), data_(data), size_(size), format_(format)
    {
        owner_->AddRef();
    }
    ~BitmapLock() override
    {
        owner_->Release();
    }
    HRESULT STDMETHODCALLTYPE GetSize(UINT *width, UINT *height) override
    {
        if (!width || !height)
        {
            return E_INVALIDARG;
        }
        *width = width_;
        *height = height_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStride(UINT *stride) override
    {
        if (!stride)
        {
            return E_INVALIDARG;
        }
        *stride = stride_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataPointer(UINT *bufferSize, ImageIOInProcPointer *data) override
    {
        if (!bufferSize || !data)
        {
            return E_INVALIDARG;
        }
        *bufferSize = size_;
        *data = data_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelFormat(ImageIOPixelFormatGUID *format) override
    {
        if (!format)
        {
            return E_INVALIDARG;
        }
        *format = format_;
        return S_OK;
    }

  private:
    ImageIOBitmap *owner_;
    UINT width_, height_, stride_;
    BYTE *data_;
    UINT size_;
    GUID format_;
};

class Bitmap final : public PixelSource<ImageIOBitmap>
{
  public:
    explicit Bitmap(Pixels pixels)
    {
        SetPixels(std::move(pixels));
    }
    HRESULT STDMETHODCALLTYPE Lock(const ImageIORect *lock, DWORD, ImageIOBitmapLock **bitmapLock) override
    {
        if (!bitmapLock)
        {
            return E_INVALIDARG;
        }
        ImageIORect r = {0, 0, static_cast<INT>(pixels_.width), static_cast<INT>(pixels_.height)};
        if (lock)
        {
            r = *lock;
        }
        if (r.X < 0 || r.Y < 0 || r.Width <= 0 || r.Height <= 0 ||
            static_cast<UINT>(r.X + r.Width) > pixels_.width || static_cast<UINT>(r.Y + r.Height) > pixels_.height)
        {
            return E_INVALIDARG;
        }
        const UINT bpp = BytesPerPixel(pixels_.format);
        const UINT stride = pixels_.Stride();
        BYTE *start = pixels_.bytes.data() + static_cast<size_t>(r.Y) * stride + static_cast<size_t>(r.X) * bpp;
        const UINT size = stride * (r.Height - 1) + r.Width * bpp;
        *bitmapLock = new BitmapLock(this, static_cast<UINT>(r.Width), static_cast<UINT>(r.Height), stride, start, size,
                                     pixels_.format);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetPalette(ImageIOPalette *) override
    {
        return IMAGEIO_ERR_UNSUPPORTEDOPERATION;
    }
    HRESULT STDMETHODCALLTYPE SetResolution(double dpiX, double dpiY) override
    {
        pixels_.dpiX = dpiX;
        pixels_.dpiY = dpiY;
        return S_OK;
    }
};

// ---- ImageIOStream ------------------------------------------------------------------------------
// 指向调用方内存的定长流（InitializeFromMemory）。
class MemoryViewStream final : public ComObject<IStream>
{
  public:
    MemoryViewStream(BYTE *data, size_t size) : data_(data), size_(size)
    {
    }
    HRESULT STDMETHODCALLTYPE Read(void *buffer, ULONG size, ULONG *read) override
    {
        const size_t count = std::min<size_t>(size, position_ < size_ ? size_ - position_ : 0);
        if (count)
        {
            std::memcpy(buffer, data_ + position_, count);
        }
        position_ += count;
        if (read)
        {
            *read = static_cast<ULONG>(count);
        }
        return count == size ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Write(const void *buffer, ULONG size, ULONG *written) override
    {
        if (position_ + size > size_)
        {
            if (written)
            {
                *written = 0;
            }
            return STG_E_MEDIUMFULL;
        }
        std::memcpy(data_ + position_, buffer, size);
        position_ += size;
        if (written)
        {
            *written = size;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *newPosition) override
    {
        LONGLONG base = origin == STREAM_SEEK_SET   ? 0
                        : origin == STREAM_SEEK_CUR ? static_cast<LONGLONG>(position_)
                                                    : static_cast<LONGLONG>(size_);
        const LONGLONG target = base + move.QuadPart;
        if (origin > STREAM_SEEK_END || target < 0 || static_cast<ULONGLONG>(target) > size_)
        {
            return STG_E_INVALIDFUNCTION;
        }
        position_ = static_cast<size_t>(target);
        if (newPosition)
        {
            newPosition->QuadPart = position_;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG *stat, DWORD) override
    {
        if (!stat)
        {
            return E_POINTER;
        }
        std::memset(stat, 0, sizeof(*stat));
        stat->type = 2;
        stat->cbSize.QuadPart = size_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream **) override
    {
        return E_NOTIMPL;
    }

  private:
    BYTE *data_;
    size_t size_;
    size_t position_ = 0;
};

class WicStream final : public ComObject<ImageIOStream>
{
  public:
    ~WicStream() override
    {
        if (inner_)
        {
            inner_->Release();
        }
    }
    HRESULT STDMETHODCALLTYPE InitializeFromIStream(IStream *stream) override
    {
        if (!stream)
        {
            return E_INVALIDARG;
        }
        if (inner_)
        {
            return IMAGEIO_ERR_WRONGSTATE;
        }
        stream->AddRef();
        inner_ = stream;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE InitializeFromFilename(const WCHAR *fileName, DWORD desiredAccess) override
    {
        if (inner_)
        {
            return IMAGEIO_ERR_WRONGSTATE;
        }
        return msimeui::apple::com::CreateFileStream(fileName, (desiredAccess & GENERIC_WRITE) != 0, &inner_);
    }
    HRESULT STDMETHODCALLTYPE InitializeFromMemory(ImageIOInProcPointer buffer, DWORD bufferSize) override
    {
        if (!buffer)
        {
            return E_INVALIDARG;
        }
        if (inner_)
        {
            return IMAGEIO_ERR_WRONGSTATE;
        }
        inner_ = new MemoryViewStream(buffer, bufferSize);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Read(void *buffer, ULONG size, ULONG *read) override
    {
        return inner_ ? inner_->Read(buffer, size, read) : IMAGEIO_ERR_NOTINITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE Write(const void *buffer, ULONG size, ULONG *written) override
    {
        return inner_ ? inner_->Write(buffer, size, written) : IMAGEIO_ERR_NOTINITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *newPosition) override
    {
        return inner_ ? inner_->Seek(move, origin, newPosition) : IMAGEIO_ERR_NOTINITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER size) override
    {
        return inner_ ? inner_->SetSize(size) : IMAGEIO_ERR_NOTINITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE Commit(DWORD flags) override
    {
        return inner_ ? inner_->Commit(flags) : IMAGEIO_ERR_NOTINITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG *stat, DWORD flags) override
    {
        return inner_ ? inner_->Stat(stat, flags) : IMAGEIO_ERR_NOTINITIALIZED;
    }
    HRESULT STDMETHODCALLTYPE Clone(IStream **stream) override
    {
        return inner_ ? inner_->Clone(stream) : IMAGEIO_ERR_NOTINITIALIZED;
    }

  private:
    IStream *inner_ = nullptr;
};

// ---- 编码器 ----------------------------------------------------------------------------------
class BitmapEncoder;

class FrameEncode final : public ComObject<ImageIOBitmapFrameEncode>
{
  public:
    explicit FrameEncode(BitmapEncoder *owner);
    ~FrameEncode() override;

    HRESULT STDMETHODCALLTYPE Initialize(IPropertyBag2 *) override
    {
        initialized_ = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSize(UINT width, UINT height) override
    {
        if (!initialized_ || width == 0 || height == 0)
        {
            return initialized_ ? E_INVALIDARG : IMAGEIO_ERR_NOTINITIALIZED;
        }
        pixels_.width = width;
        pixels_.height = height;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetResolution(double dpiX, double dpiY) override
    {
        pixels_.dpiX = dpiX;
        pixels_.dpiY = dpiY;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetPixelFormat(ImageIOPixelFormatGUID *pixelFormat) override
    {
        if (!pixelFormat)
        {
            return E_INVALIDARG;
        }
        // PNG 编码器能直接写的格式原样接受，其余改成最接近的 32bppBGRA（ImageIO 的做法：改写出参）。
        if (!IsConvertibleTarget(*pixelFormat) && *pixelFormat != ImageIOPixelFormat24bppBGR &&
            *pixelFormat != ImageIOPixelFormat32bppBGR && *pixelFormat != ImageIOPixelFormat8bppGray)
        {
            *pixelFormat = ImageIOPixelFormat32bppBGRA;
        }
        pixels_.format = *pixelFormat;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE WritePixels(UINT lineCount, UINT stride, UINT bufferSize, BYTE *data) override
    {
        if (pixels_.width == 0 || !data)
        {
            return pixels_.width == 0 ? IMAGEIO_ERR_WRONGSTATE : E_INVALIDARG;
        }
        const UINT rowBytes = pixels_.Stride();
        if (stride < rowBytes || written_ + lineCount > pixels_.height ||
            static_cast<size_t>(bufferSize) < static_cast<size_t>(stride) * (lineCount - 1) + rowBytes)
        {
            return E_INVALIDARG;
        }
        pixels_.bytes.resize(static_cast<size_t>(rowBytes) * pixels_.height);
        for (UINT line = 0; line < lineCount; ++line)
        {
            std::memcpy(pixels_.bytes.data() + static_cast<size_t>(written_ + line) * rowBytes,
                        data + static_cast<size_t>(line) * stride, rowBytes);
        }
        written_ += lineCount;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE WriteSource(ImageIOBitmapSource *source, ImageIORect *rect) override
    {
        Pixels input;
        HRESULT hr = ReadSource(source, input);
        if (FAILED(hr))
        {
            return hr;
        }
        if (rect)
        {
            Pixels clipped;
            clipped.width = rect->Width;
            clipped.height = rect->Height;
            clipped.format = input.format;
            clipped.bytes.resize(static_cast<size_t>(clipped.Stride()) * clipped.height);
            if (FAILED(hr = CopyOut(input, rect, clipped.Stride(), static_cast<UINT>(clipped.bytes.size()),
                                    clipped.bytes.data())))
            {
                return hr;
            }
            clipped.dpiX = input.dpiX;
            clipped.dpiY = input.dpiY;
            input = std::move(clipped);
        }
        if (pixels_.width == 0)
        {
            pixels_.width = input.width;
            pixels_.height = input.height;
        }
        if (input.format != pixels_.format)
        {
            Pixels converted;
            if (FAILED(hr = Convert(input, IsConvertibleTarget(pixels_.format) ? pixels_.format
                                                                                : ImageIOPixelFormat32bppBGRA,
                                    converted)))
            {
                return hr;
            }
            pixels_.format = converted.format;
            input = std::move(converted);
        }
        if (input.width != pixels_.width || written_ + input.height > pixels_.height)
        {
            return E_INVALIDARG;
        }
        return WritePixels(input.height, input.Stride(), static_cast<UINT>(input.bytes.size()), input.bytes.data());
    }
    HRESULT STDMETHODCALLTYPE Commit() override;

  private:
    BitmapEncoder *owner_;
    bool initialized_ = false;
    UINT written_ = 0;
    Pixels pixels_;
};

class BitmapEncoder final : public ComObject<ImageIOBitmapEncoder>
{
  public:
    explicit BitmapEncoder(GUID container) : container_(container)
    {
    }
    ~BitmapEncoder() override
    {
        if (stream_)
        {
            stream_->Release();
        }
    }
    HRESULT STDMETHODCALLTYPE Initialize(IStream *stream, ImageIOBitmapEncoderCacheOption) override
    {
        if (!stream)
        {
            return E_INVALIDARG;
        }
        if (stream_)
        {
            return IMAGEIO_ERR_WRONGSTATE;
        }
        stream->AddRef();
        stream_ = stream;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetContainerFormat(GUID *containerFormat) override
    {
        if (!containerFormat)
        {
            return E_INVALIDARG;
        }
        *containerFormat = container_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateNewFrame(ImageIOBitmapFrameEncode **frameEncode,
                                             IPropertyBag2 **encoderOptions) override
    {
        if (!frameEncode)
        {
            return E_INVALIDARG;
        }
        if (!stream_)
        {
            return IMAGEIO_ERR_NOTINITIALIZED;
        }
        if (encoderOptions)
        {
            *encoderOptions = nullptr;
        }
        *frameEncode = new FrameEncode(this);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Commit() override
    {
        if (!stream_ || frames_.empty())
        {
            return IMAGEIO_ERR_WRONGSTATE;
        }
        CFStringRef type = container_ == ImageIOContainerFormatJpeg ? CFSTR("public.jpeg") : CFSTR("public.png");
        CFMutableDataRef data = CFDataCreateMutable(kCFAllocatorDefault, 0);
        CGImageDestinationRef destination =
            CGImageDestinationCreateWithData(data, type, frames_.size(), nullptr);
        if (!destination)
        {
            CFRelease(data);
            return E_FAIL;
        }
        for (const Pixels &frame : frames_)
        {
            Pixels bgra;
            if (frame.format == ImageIOPixelFormat32bppBGRA)
            {
                bgra = frame;
            }
            else if (FAILED(Convert(frame, ImageIOPixelFormat32bppBGRA, bgra)))
            {
                CFRelease(destination);
                CFRelease(data);
                return IMAGEIO_ERR_UNSUPPORTEDPIXELFORMAT;
            }
            const bool opaque = frame.format == ImageIOPixelFormat24bppBGR ||
                                frame.format == ImageIOPixelFormat32bppBGR ||
                                frame.format == ImageIOPixelFormat8bppGray;
            CFDataRef bytes = CFDataCreate(kCFAllocatorDefault, bgra.bytes.data(), static_cast<CFIndex>(bgra.bytes.size()));
            CGDataProviderRef provider = CGDataProviderCreateWithCFData(bytes);
            CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CGImageRef image = CGImageCreate(
                bgra.width, bgra.height, 8, 32, bgra.width * 4, srgb,
                static_cast<CGBitmapInfo>(opaque ? kCGImageAlphaNoneSkipFirst : kCGImageAlphaFirst) | kCGBitmapByteOrder32Little, provider,
                nullptr, false, kCGRenderingIntentDefault);
            CGColorSpaceRelease(srgb);
            CGDataProviderRelease(provider);
            CFRelease(bytes);
            if (!image)
            {
                CFRelease(destination);
                CFRelease(data);
                return E_FAIL;
            }
            const double dpiX = frame.dpiX;
            const double dpiY = frame.dpiY;
            CFNumberRef x = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &dpiX);
            CFNumberRef y = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &dpiY);
            const void *keys[] = {kCGImagePropertyDPIWidth, kCGImagePropertyDPIHeight};
            const void *values[] = {x, y};
            CFDictionaryRef properties = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 2,
                                                            &kCFTypeDictionaryKeyCallBacks,
                                                            &kCFTypeDictionaryValueCallBacks);
            CGImageDestinationAddImage(destination, image, properties);
            CFRelease(properties);
            CFRelease(x);
            CFRelease(y);
            CGImageRelease(image);
        }
        const bool ok = CGImageDestinationFinalize(destination);
        CFRelease(destination);
        HRESULT hr = ok ? S_OK : E_FAIL;
        if (ok)
        {
            ULONG written = 0;
            hr = stream_->Write(CFDataGetBytePtr(data), static_cast<ULONG>(CFDataGetLength(data)), &written);
            if (SUCCEEDED(hr))
            {
                hr = stream_->Commit(STGC_DEFAULT);
            }
        }
        CFRelease(data);
        frames_.clear();
        return hr;
    }

    void AddFrame(Pixels pixels)
    {
        frames_.push_back(std::move(pixels));
    }

  private:
    GUID container_;
    IStream *stream_ = nullptr;
    std::vector<Pixels> frames_;
};

FrameEncode::FrameEncode(BitmapEncoder *owner) : owner_(owner)
{
    owner_->AddRef();
}

FrameEncode::~FrameEncode()
{
    owner_->Release();
}

HRESULT FrameEncode::Commit()
{
    if (pixels_.width == 0 || written_ != pixels_.height)
    {
        return IMAGEIO_ERR_WRONGSTATE;
    }
    owner_->AddFrame(pixels_);
    return S_OK;
}

// ---- 工厂 ------------------------------------------------------------------------------------
class ImagingFactory final : public ComObject<ImageIOImagingFactory>
{
  public:
    HRESULT STDMETHODCALLTYPE CreateDecoderFromFilename(const WCHAR *filename, const GUID *, DWORD,
                                                        ImageIODecodeOptions, ImageIOBitmapDecoder **decoder) override
    {
        if (!filename || !decoder)
        {
            return E_INVALIDARG;
        }
        *decoder = nullptr;
        IStream *stream = nullptr;
        HRESULT hr = msimeui::apple::com::CreateFileStream(filename, false, &stream);
        if (FAILED(hr))
        {
            return hr;
        }
        hr = CreateDecoderFromStream(stream, nullptr, ImageIODecodeMetadataCacheOnLoad, decoder);
        // 解码器拿到的是整份字节，不留文件句柄（皮肤图在运行时可以被替换或删除）。
        stream->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateDecoderFromStream(IStream *stream, const GUID *, ImageIODecodeOptions,
                                                      ImageIOBitmapDecoder **decoder) override
    {
        if (!stream || !decoder)
        {
            return E_INVALIDARG;
        }
        std::uint8_t *data = nullptr;
        size_t size = 0;
        if (!msimeui::apple::com::ReadWholeStream(stream, &data, &size))
        {
            return E_FAIL;
        }
        const HRESULT hr = BitmapDecoder::Create(data, size, decoder);
        std::free(data);
        return hr;
    }
    HRESULT STDMETHODCALLTYPE CreateFormatConverter(ImageIOFormatConverter **formatConverter) override
    {
        return msimeui::apple::com::Hand(new FormatConverter(), formatConverter);
    }
    HRESULT STDMETHODCALLTYPE CreateBitmapScaler(ImageIOBitmapScaler **bitmapScaler) override
    {
        return msimeui::apple::com::Hand(new BitmapScaler(), bitmapScaler);
    }
    HRESULT STDMETHODCALLTYPE CreateBitmapClipper(ImageIOBitmapClipper **bitmapClipper) override
    {
        return msimeui::apple::com::Hand(new BitmapClipper(), bitmapClipper);
    }
    HRESULT STDMETHODCALLTYPE CreateStream(ImageIOStream **wicStream) override
    {
        return msimeui::apple::com::Hand(new WicStream(), wicStream);
    }
    HRESULT STDMETHODCALLTYPE CreateEncoder(REFGUID containerFormat, const GUID *, ImageIOBitmapEncoder **encoder) override
    {
        if (!encoder)
        {
            return E_INVALIDARG;
        }
        *encoder = nullptr;
        if (containerFormat != ImageIOContainerFormatPng && containerFormat != ImageIOContainerFormatJpeg)
        {
            return IMAGEIO_ERR_COMPONENTNOTFOUND;
        }
        *encoder = new BitmapEncoder(containerFormat);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateBitmap(UINT width, UINT height, REFWICPixelFormatGUID pixelFormat,
                                           ImageIOBitmapCreateCacheOption, ImageIOBitmap **bitmap) override
    {
        if (!bitmap || width == 0 || height == 0 || BytesPerPixel(pixelFormat) == 0)
        {
            return E_INVALIDARG;
        }
        Pixels pixels;
        pixels.width = width;
        pixels.height = height;
        pixels.format = pixelFormat;
        pixels.bytes.assign(static_cast<size_t>(pixels.Stride()) * height, 0);
        *bitmap = new Bitmap(std::move(pixels));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateBitmapFromSource(ImageIOBitmapSource *source, ImageIOBitmapCreateCacheOption,
                                                     ImageIOBitmap **bitmap) override
    {
        if (!bitmap)
        {
            return E_INVALIDARG;
        }
        *bitmap = nullptr;
        Pixels pixels;
        const HRESULT hr = ReadSource(source, pixels);
        if (FAILED(hr))
        {
            return hr;
        }
        *bitmap = new Bitmap(std::move(pixels));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateBitmapFromMemory(UINT width, UINT height, REFWICPixelFormatGUID pixelFormat,
                                                     UINT stride, UINT bufferSize, BYTE *buffer,
                                                     ImageIOBitmap **bitmap) override
    {
        const UINT bpp = BytesPerPixel(pixelFormat);
        if (!bitmap || !buffer || width == 0 || height == 0 || bpp == 0 || stride < width * bpp ||
            static_cast<size_t>(bufferSize) < static_cast<size_t>(stride) * (height - 1) + width * bpp)
        {
            return E_INVALIDARG;
        }
        Pixels pixels;
        pixels.width = width;
        pixels.height = height;
        pixels.format = pixelFormat;
        pixels.bytes.resize(static_cast<size_t>(pixels.Stride()) * height);
        for (UINT row = 0; row < height; ++row)
        {
            std::memcpy(pixels.bytes.data() + static_cast<size_t>(row) * pixels.Stride(),
                        buffer + static_cast<size_t>(row) * stride, pixels.Stride());
        }
        *bitmap = new Bitmap(std::move(pixels));
        return S_OK;
    }
};
} // namespace

ImageIOImagingFactory *CreateImagingFactory()
{
    return new ImagingFactory();
}
} // namespace msimeui::apple::imageio
