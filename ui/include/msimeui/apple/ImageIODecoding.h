#pragma once

// ImageIO 图片解码接口，实现在 ui/src/apple/imageio*.cpp。接口形状、方法名与参考实现所用的图片解码接口一致。
// 解码器支持 PNG、JPEG、GIF、BMP、WebP、HEIC、TIFF、ICO（ImageIO 能读的都行）；GIF 自带解析器，帧是原始帧矩形
// （不合成），元数据查询支持 /logscrdesc/Width|Height、/imgdesc/Left|Top|Width|Height、
// /grctlext/Delay|Disposal|TransparencyFlag|TransparentColorIndex、/appext/application|data。
// 格式转换只支持输出 32bppPBGRA / 32bppBGRA / 32bppRGBA / 32bppPRGBA；编码器支持 PNG、JPEG。名字映射见 README.md。
#include "AppleRef.h"

using ImageIOPixelFormatGUID = GUID;
using REFWICPixelFormatGUID = const GUID &;
using ImageIOInProcPointer = BYTE *;
using ImageIOColor = UINT32;

struct ImageIORect
{
    INT X;
    INT Y;
    INT Width;
    INT Height;
};

enum ImageIODecodeOptions : UINT32
{
    ImageIODecodeMetadataCacheOnDemand = 0,
    ImageIODecodeMetadataCacheOnLoad = 1,
};
enum ImageIOBitmapCreateCacheOption : UINT32
{
    ImageIOBitmapNoCache = 0,
    ImageIOBitmapCacheOnDemand = 1,
    ImageIOBitmapCacheOnLoad = 2,
};
enum ImageIOBitmapDitherType : UINT32
{
    ImageIOBitmapDitherTypeNone = 0,
    ImageIOBitmapDitherTypeSolid = 0,
    ImageIOBitmapDitherTypeOrdered4x4 = 1,
    ImageIOBitmapDitherTypeErrorDiffusion = 8,
};
enum ImageIOBitmapPaletteType : UINT32
{
    ImageIOBitmapPaletteTypeCustom = 0,
    ImageIOBitmapPaletteTypeMedianCut = 1,
    ImageIOBitmapPaletteTypeFixedBW = 2,
};
enum ImageIOBitmapInterpolationMode : UINT32
{
    ImageIOBitmapInterpolationModeNearestNeighbor = 0,
    ImageIOBitmapInterpolationModeLinear = 1,
    ImageIOBitmapInterpolationModeCubic = 2,
    ImageIOBitmapInterpolationModeFant = 3,
    ImageIOBitmapInterpolationModeHighQualityCubic = 4,
};
enum ImageIOBitmapEncoderCacheOption : UINT32
{
    ImageIOBitmapEncoderCacheInMemory = 0,
    ImageIOBitmapEncoderCacheTempFile = 1,
    ImageIOBitmapEncoderNoCache = 2,
};
enum ImageIOBitmapLockFlags : UINT32
{
    ImageIOBitmapLockRead = 1,
    ImageIOBitmapLockWrite = 2,
};

#define IMAGEIO_ERR_GENERIC_ERROR E_FAIL
#define IMAGEIO_ERR_UNSUPPORTEDPIXELFORMAT (static_cast<HRESULT>(0x88982F80u))
#define IMAGEIO_ERR_COMPONENTNOTFOUND (static_cast<HRESULT>(0x88982F50u))
#define IMAGEIO_ERR_PROPERTYNOTFOUND (static_cast<HRESULT>(0x88982F40u))
#define IMAGEIO_ERR_FRAMEMISSING (static_cast<HRESULT>(0x88982F62u))
#define IMAGEIO_ERR_BADIMAGE (static_cast<HRESULT>(0x88982F60u))
#define IMAGEIO_ERR_UNKNOWNIMAGEFORMAT (static_cast<HRESULT>(0x88982F07u))
#define IMAGEIO_ERR_WRONGSTATE (static_cast<HRESULT>(0x88982F04u))
#define IMAGEIO_ERR_NOTINITIALIZED (static_cast<HRESULT>(0x88982F0Cu))
#define IMAGEIO_ERR_UNSUPPORTEDOPERATION (static_cast<HRESULT>(0x88982F81u))

// 与 Windows SDK 相同的 GUID 值
inline constexpr GUID ImageIOContainerFormatBmp = {0x0af1d87e, 0xfcfe, 0x4188, {0xbd, 0xeb, 0xa7, 0x90, 0x64, 0x71, 0xcb, 0xe3}};
inline constexpr GUID ImageIOContainerFormatPng = {0x1b7cfaf4, 0x713f, 0x473c, {0xbb, 0xcd, 0x61, 0x37, 0x42, 0x5f, 0xae, 0xaf}};
inline constexpr GUID ImageIOContainerFormatIco = {0xa3a860c4, 0x338f, 0x4c17, {0x91, 0x9a, 0xfb, 0xa4, 0xb5, 0x62, 0x8f, 0x21}};
inline constexpr GUID ImageIOContainerFormatJpeg = {0x19e4a5aa, 0x5662, 0x4fc5, {0xa0, 0xc0, 0x17, 0x58, 0x02, 0x8e, 0x10, 0x57}};
inline constexpr GUID ImageIOContainerFormatTiff = {0x163bcc30, 0xe2e9, 0x4f0b, {0x96, 0x1d, 0xa3, 0xe9, 0xfd, 0xb7, 0x88, 0xa3}};
inline constexpr GUID ImageIOContainerFormatGif = {0x1f8a5601, 0x7d4d, 0x4cbd, {0x9c, 0x82, 0x1b, 0xc8, 0xd4, 0xee, 0xb9, 0xa5}};
inline constexpr GUID ImageIOContainerFormatWebp = {0xe094b0e2, 0x67f2, 0x45b3, {0xb0, 0xea, 0x11, 0x53, 0x37, 0xca, 0x7c, 0xf3}};
inline constexpr GUID ImageIOContainerFormatHeif = {0xe1e62521, 0x6787, 0x405b, {0xa3, 0x39, 0x50, 0x07, 0x15, 0xb5, 0x76, 0x3f}};

inline constexpr GUID ImageIOPixelFormatDontCare = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x00}};
inline constexpr GUID ImageIOPixelFormat8bppIndexed = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x04}};
inline constexpr GUID ImageIOPixelFormat8bppGray = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x08}};
inline constexpr GUID ImageIOPixelFormat24bppBGR = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0c}};
inline constexpr GUID ImageIOPixelFormat24bppRGB = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0d}};
inline constexpr GUID ImageIOPixelFormat32bppBGR = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0e}};
inline constexpr GUID ImageIOPixelFormat32bppBGRA = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f}};
inline constexpr GUID ImageIOPixelFormat32bppPBGRA = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10}};
inline constexpr GUID ImageIOPixelFormat32bppRGBA = {0xf5c7ad2d, 0x6a8d, 0x43dd, {0xa7, 0xa8, 0xa2, 0x99, 0x35, 0x26, 0x1a, 0xe9}};
inline constexpr GUID ImageIOPixelFormat32bppPRGBA = {0x3cc4a650, 0xa527, 0x4d37, {0xa9, 0x16, 0x31, 0x42, 0xc7, 0xeb, 0xed, 0xba}};

inline constexpr CLSID CLSID_ImageIOImagingFactory = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};

MSIME_COM_IID(ImageIOImagingFactory)
MSIME_COM_IID(ImageIOBitmapSource)
MSIME_COM_IID(ImageIOBitmap)
MSIME_COM_IID(ImageIOBitmapLock)
MSIME_COM_IID(ImageIOBitmapFrameDecode)
MSIME_COM_IID(ImageIOBitmapDecoder)
MSIME_COM_IID(ImageIOFormatConverter)
MSIME_COM_IID(ImageIOBitmapScaler)
MSIME_COM_IID(ImageIOBitmapClipper)
MSIME_COM_IID(ImageIOMetadataQueryReader)
MSIME_COM_IID(ImageIOStream)
MSIME_COM_IID(ImageIOBitmapEncoder)
MSIME_COM_IID(ImageIOBitmapFrameEncode)
MSIME_COM_IID(ImageIOPalette)
MSIME_COM_IID(ImageIOColorContext)
MSIME_COM_IID(IPropertyBag2)

struct ImageIOPalette : public IUnknown
{
    using MsimeParent = IUnknown;
};
struct ImageIOColorContext : public IUnknown
{
    using MsimeParent = IUnknown;
};
struct IPropertyBag2 : public IUnknown
{
    using MsimeParent = IUnknown;
};

struct ImageIOBitmapSource : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE GetSize(UINT *width, UINT *height) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPixelFormat(ImageIOPixelFormatGUID *pixelFormat) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResolution(double *dpiX, double *dpiY) = 0;
    virtual HRESULT STDMETHODCALLTYPE CopyPalette(ImageIOPalette *palette) = 0;
    virtual HRESULT STDMETHODCALLTYPE CopyPixels(const ImageIORect *rect, UINT stride, UINT bufferSize, BYTE *buffer) = 0;
};

struct ImageIOBitmapLock : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE GetSize(UINT *width, UINT *height) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStride(UINT *stride) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDataPointer(UINT *bufferSize, ImageIOInProcPointer *data) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPixelFormat(ImageIOPixelFormatGUID *pixelFormat) = 0;
};

struct ImageIOBitmap : public ImageIOBitmapSource
{
    using MsimeParent = ImageIOBitmapSource;
    virtual HRESULT STDMETHODCALLTYPE Lock(const ImageIORect *lock, DWORD flags, ImageIOBitmapLock **bitmapLock) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPalette(ImageIOPalette *palette) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetResolution(double dpiX, double dpiY) = 0;
};

struct ImageIOMetadataQueryReader : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE GetContainerFormat(GUID *containerFormat) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLocation(UINT maxLength, WCHAR *namespaceBuffer, UINT *actualLength) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMetadataByName(const WCHAR *name, PROPVARIANT *value) = 0;
};

struct ImageIOBitmapFrameDecode : public ImageIOBitmapSource
{
    using MsimeParent = ImageIOBitmapSource;
    virtual HRESULT STDMETHODCALLTYPE GetMetadataQueryReader(ImageIOMetadataQueryReader **metadataQueryReader) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetColorContexts(UINT count, ImageIOColorContext **colorContexts,
                                                       UINT *actualCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetThumbnail(ImageIOBitmapSource **thumbnail) = 0;
};

struct ImageIOBitmapDecoder : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE GetContainerFormat(GUID *containerFormat) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMetadataQueryReader(ImageIOMetadataQueryReader **metadataQueryReader) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFrameCount(UINT *count) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFrame(UINT index, ImageIOBitmapFrameDecode **bitmapFrame) = 0;
};

struct ImageIOFormatConverter : public ImageIOBitmapSource
{
    using MsimeParent = ImageIOBitmapSource;
    virtual HRESULT STDMETHODCALLTYPE Initialize(ImageIOBitmapSource *source, REFWICPixelFormatGUID dstFormat,
                                                 ImageIOBitmapDitherType dither, ImageIOPalette *palette,
                                                 double alphaThresholdPercent,
                                                 ImageIOBitmapPaletteType paletteTranslate) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanConvert(REFWICPixelFormatGUID srcPixelFormat,
                                                 REFWICPixelFormatGUID dstPixelFormat, BOOL *canConvert) = 0;
};

struct ImageIOBitmapScaler : public ImageIOBitmapSource
{
    using MsimeParent = ImageIOBitmapSource;
    virtual HRESULT STDMETHODCALLTYPE Initialize(ImageIOBitmapSource *source, UINT width, UINT height,
                                                 ImageIOBitmapInterpolationMode mode) = 0;
};

struct ImageIOBitmapClipper : public ImageIOBitmapSource
{
    using MsimeParent = ImageIOBitmapSource;
    virtual HRESULT STDMETHODCALLTYPE Initialize(ImageIOBitmapSource *source, const ImageIORect *rect) = 0;
};

struct ImageIOStream : public IStream
{
    using MsimeParent = IStream;
    virtual HRESULT STDMETHODCALLTYPE InitializeFromIStream(IStream *stream) = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeFromFilename(const WCHAR *fileName, DWORD desiredAccess) = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeFromMemory(ImageIOInProcPointer buffer, DWORD bufferSize) = 0;
};

struct ImageIOBitmapFrameEncode : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE Initialize(IPropertyBag2 *encoderOptions) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSize(UINT width, UINT height) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetResolution(double dpiX, double dpiY) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPixelFormat(ImageIOPixelFormatGUID *pixelFormat) = 0;
    virtual HRESULT STDMETHODCALLTYPE WritePixels(UINT lineCount, UINT stride, UINT bufferSize, BYTE *pixels) = 0;
    virtual HRESULT STDMETHODCALLTYPE WriteSource(ImageIOBitmapSource *bitmapSource, ImageIORect *rect) = 0;
    virtual HRESULT STDMETHODCALLTYPE Commit() = 0;
};

struct ImageIOBitmapEncoder : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE Initialize(IStream *stream, ImageIOBitmapEncoderCacheOption cacheOption) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetContainerFormat(GUID *containerFormat) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateNewFrame(ImageIOBitmapFrameEncode **frameEncode,
                                                     IPropertyBag2 **encoderOptions) = 0;
    virtual HRESULT STDMETHODCALLTYPE Commit() = 0;
};

struct ImageIOImagingFactory : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE CreateDecoderFromFilename(const WCHAR *filename, const GUID *vendor,
                                                                DWORD desiredAccess, ImageIODecodeOptions metadataOptions,
                                                                ImageIOBitmapDecoder **decoder) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDecoderFromStream(IStream *stream, const GUID *vendor,
                                                              ImageIODecodeOptions metadataOptions,
                                                              ImageIOBitmapDecoder **decoder) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateFormatConverter(ImageIOFormatConverter **formatConverter) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateBitmapScaler(ImageIOBitmapScaler **bitmapScaler) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateBitmapClipper(ImageIOBitmapClipper **bitmapClipper) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateStream(ImageIOStream **wicStream) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateEncoder(REFGUID containerFormat, const GUID *vendor,
                                                    ImageIOBitmapEncoder **encoder) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateBitmap(UINT width, UINT height, REFWICPixelFormatGUID pixelFormat,
                                                   ImageIOBitmapCreateCacheOption option, ImageIOBitmap **bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateBitmapFromSource(ImageIOBitmapSource *source,
                                                             ImageIOBitmapCreateCacheOption option,
                                                             ImageIOBitmap **bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateBitmapFromMemory(UINT width, UINT height,
                                                             REFWICPixelFormatGUID pixelFormat, UINT stride,
                                                             UINT bufferSize, BYTE *buffer, ImageIOBitmap **bitmap) = 0;
};
