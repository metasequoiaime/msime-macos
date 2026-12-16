#pragma once

// Quartz（CoreGraphics）2D 绘图接口，实现在 ui/src/apple/quartz_*.cpp。接口形状、方法名、参数语义与参考实现
// （msime-windows）所用的 2D 绘图接口一致，绘制代码可以逐行对照搬过来；只声明参考实现及其各个界面模块真正
// 用到的部分，未实现的方法返回 E_NOTIMPL。坐标系：左上原点、Y 向下、单位 DIP；渲染目标的 DPI 决定 DIP 与
// 设备像素的比例。名字映射见同目录的 README.md。
//
// 已知差异（详见 docs/porting-log.md 的 ## ui）：
//  - QuartzHwndRenderTarget 只能画在 msimeui 宿主窗口上，并且只在该窗口的 WM_PAINT 期间真正出图。
//  - 窗口渲染目标的 DPI 是 96 × backing scale（Retina 上 192），像素对齐代码因此按物理像素对齐。
//  - 文本抗锯齿只有开/关两种（macOS 没有 ClearType）；QUARTZ_TEXT_ANTIALIAS_MODE_ALIASED 关闭抗锯齿。
//  - 效果只有 CLSID_QuartzGaussianBlur。
#include "AppleRef.h"

#include <cfloat>
#include <cmath>
#include <cstdint>

// ---------------------------------------------------------------------------------------------
// 像素格式与错误码
// ---------------------------------------------------------------------------------------------
enum QUARTZ_FORMAT : UINT32
{
    QUARTZ_FORMAT_UNKNOWN = 0,
    QUARTZ_FORMAT_R8G8B8A8_UNORM = 28,
    QUARTZ_FORMAT_A8_UNORM = 65,
    QUARTZ_FORMAT_B8G8R8A8_UNORM = 87,
    QUARTZ_FORMAT_B8G8R8X8_UNORM = 88,
};

#define QUARTZERR_RECREATE_TARGET (static_cast<HRESULT>(0x8899000Cu))
#define QUARTZERR_WRONG_STATE (static_cast<HRESULT>(0x88990001u))
#define QUARTZERR_NOT_INITIALIZED (static_cast<HRESULT>(0x88990002u))
#define QUARTZERR_UNSUPPORTED_OPERATION (static_cast<HRESULT>(0x88990003u))
#define QUARTZERR_BITMAP_CANNOT_DRAW (static_cast<HRESULT>(0x88990021u))
#define QUARTZERR_INVALID_TARGET (static_cast<HRESULT>(0x88990029u))
#define QUARTZERR_POP_CALL_DID_NOT_MATCH_PUSH (static_cast<HRESULT>(0x88990019u))
#define QUARTZERR_DEVICE_REMOVED (static_cast<HRESULT>(0x887A0005u))
#define QUARTZERR_DEVICE_RESET (static_cast<HRESULT>(0x887A0007u))

enum QUARTZ_ALPHA_MODE : UINT32
{
    QUARTZ_ALPHA_MODE_UNKNOWN = 0,
    QUARTZ_ALPHA_MODE_PREMULTIPLIED = 1,
    QUARTZ_ALPHA_MODE_STRAIGHT = 2,
    QUARTZ_ALPHA_MODE_IGNORE = 3,
};

struct QUARTZ_PIXEL_FORMAT
{
    QUARTZ_FORMAT format;
    QUARTZ_ALPHA_MODE alphaMode;
};

struct QUARTZ_POINT_2F
{
    FLOAT x;
    FLOAT y;
};
struct QUARTZ_POINT_2U
{
    UINT32 x;
    UINT32 y;
};
struct QUARTZ_SIZE_F
{
    FLOAT width;
    FLOAT height;
};
struct QUARTZ_SIZE_U
{
    UINT32 width;
    UINT32 height;
};
struct QUARTZ_RECT_F
{
    FLOAT left;
    FLOAT top;
    FLOAT right;
    FLOAT bottom;
};
struct QUARTZ_RECT_U
{
    UINT32 left;
    UINT32 top;
    UINT32 right;
    UINT32 bottom;
};
struct QUARTZ_MATRIX_3X2_F
{
    union
    {
        struct
        {
            FLOAT _11, _12;
            FLOAT _21, _22;
            FLOAT _31, _32;
        };
        FLOAT m[3][2];
    };
};
struct QUARTZ_COLOR_F
{
    FLOAT r;
    FLOAT g;
    FLOAT b;
    FLOAT a;
};
using QUARTZ_TAG = UINT64;
struct QUARTZ_MATRIX_4X4_F
{
    FLOAT m[4][4];
};

// ---------------------------------------------------------------------------------------------
// 枚举与结构
// ---------------------------------------------------------------------------------------------
enum QUARTZ_ANTIALIAS_MODE : UINT32
{
    QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE = 0,
    QUARTZ_ANTIALIAS_MODE_ALIASED = 1,
};
enum QUARTZ_TEXT_ANTIALIAS_MODE : UINT32
{
    QUARTZ_TEXT_ANTIALIAS_MODE_DEFAULT = 0,
    QUARTZ_TEXT_ANTIALIAS_MODE_CLEARTYPE = 1,
    QUARTZ_TEXT_ANTIALIAS_MODE_GRAYSCALE = 2,
    QUARTZ_TEXT_ANTIALIAS_MODE_ALIASED = 3,
};
enum QUARTZ_BITMAP_INTERPOLATION_MODE : UINT32
{
    QUARTZ_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR = 0,
    QUARTZ_BITMAP_INTERPOLATION_MODE_LINEAR = 1,
};
enum QUARTZ_INTERPOLATION_MODE : UINT32
{
    QUARTZ_INTERPOLATION_MODE_NEAREST_NEIGHBOR = 0,
    QUARTZ_INTERPOLATION_MODE_LINEAR = 1,
    QUARTZ_INTERPOLATION_MODE_CUBIC = 2,
    QUARTZ_INTERPOLATION_MODE_MULTI_SAMPLE_LINEAR = 3,
    QUARTZ_INTERPOLATION_MODE_ANISOTROPIC = 4,
    QUARTZ_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC = 5,
};
enum QUARTZ_DRAW_TEXT_OPTIONS : UINT32
{
    QUARTZ_DRAW_TEXT_OPTIONS_NO_SNAP = 0x1,
    QUARTZ_DRAW_TEXT_OPTIONS_CLIP = 0x2,
    QUARTZ_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT = 0x4,
    QUARTZ_DRAW_TEXT_OPTIONS_DISABLE_COLOR_BITMAP_SNAPPING = 0x8,
    QUARTZ_DRAW_TEXT_OPTIONS_NONE = 0x0,
};
constexpr QUARTZ_DRAW_TEXT_OPTIONS operator|(QUARTZ_DRAW_TEXT_OPTIONS a, QUARTZ_DRAW_TEXT_OPTIONS b)
{
    return static_cast<QUARTZ_DRAW_TEXT_OPTIONS>(static_cast<UINT32>(a) | static_cast<UINT32>(b));
}
enum QUARTZ_EXTEND_MODE : UINT32
{
    QUARTZ_EXTEND_MODE_CLAMP = 0,
    QUARTZ_EXTEND_MODE_WRAP = 1,
    QUARTZ_EXTEND_MODE_MIRROR = 2,
};
enum QUARTZ_FIGURE_BEGIN : UINT32
{
    QUARTZ_FIGURE_BEGIN_FILLED = 0,
    QUARTZ_FIGURE_BEGIN_HOLLOW = 1,
};
enum QUARTZ_FIGURE_END : UINT32
{
    QUARTZ_FIGURE_END_OPEN = 0,
    QUARTZ_FIGURE_END_CLOSED = 1,
};
enum QUARTZ_PATH_SEGMENT : UINT32
{
    QUARTZ_PATH_SEGMENT_NONE = 0,
    QUARTZ_PATH_SEGMENT_FORCE_UNSTROKED = 1,
    QUARTZ_PATH_SEGMENT_FORCE_ROUND_LINE_JOIN = 2,
};
enum QUARTZ_FILL_MODE : UINT32
{
    QUARTZ_FILL_MODE_ALTERNATE = 0,
    QUARTZ_FILL_MODE_WINDING = 1,
};
enum QUARTZ_SWEEP_DIRECTION : UINT32
{
    QUARTZ_SWEEP_DIRECTION_COUNTER_CLOCKWISE = 0,
    QUARTZ_SWEEP_DIRECTION_CLOCKWISE = 1,
};
enum QUARTZ_ARC_SIZE : UINT32
{
    QUARTZ_ARC_SIZE_SMALL = 0,
    QUARTZ_ARC_SIZE_LARGE = 1,
};
enum QUARTZ_CAP_STYLE : UINT32
{
    QUARTZ_CAP_STYLE_FLAT = 0,
    QUARTZ_CAP_STYLE_SQUARE = 1,
    QUARTZ_CAP_STYLE_ROUND = 2,
    QUARTZ_CAP_STYLE_TRIANGLE = 3,
};
enum QUARTZ_LINE_JOIN : UINT32
{
    QUARTZ_LINE_JOIN_MITER = 0,
    QUARTZ_LINE_JOIN_BEVEL = 1,
    QUARTZ_LINE_JOIN_ROUND = 2,
    QUARTZ_LINE_JOIN_MITER_OR_BEVEL = 3,
};
enum QUARTZ_DASH_STYLE : UINT32
{
    QUARTZ_DASH_STYLE_SOLID = 0,
    QUARTZ_DASH_STYLE_DASH = 1,
    QUARTZ_DASH_STYLE_DOT = 2,
    QUARTZ_DASH_STYLE_DASH_DOT = 3,
    QUARTZ_DASH_STYLE_DASH_DOT_DOT = 4,
    QUARTZ_DASH_STYLE_CUSTOM = 5,
};
enum QUARTZ_COMBINE_MODE : UINT32
{
    QUARTZ_COMBINE_MODE_UNION = 0,
    QUARTZ_COMBINE_MODE_INTERSECT = 1,
    QUARTZ_COMBINE_MODE_XOR = 2,
    QUARTZ_COMBINE_MODE_EXCLUDE = 3,
};
enum QUARTZ_GEOMETRY_RELATION : UINT32
{
    QUARTZ_GEOMETRY_RELATION_UNKNOWN = 0,
    QUARTZ_GEOMETRY_RELATION_DISJOINT = 1,
    QUARTZ_GEOMETRY_RELATION_IS_CONTAINED = 2,
    QUARTZ_GEOMETRY_RELATION_CONTAINS = 3,
    QUARTZ_GEOMETRY_RELATION_OVERLAP = 4,
};
enum QUARTZ_GEOMETRY_SIMPLIFICATION_OPTION : UINT32
{
    QUARTZ_GEOMETRY_SIMPLIFICATION_OPTION_CUBICS_AND_LINES = 0,
    QUARTZ_GEOMETRY_SIMPLIFICATION_OPTION_LINES = 1,
};
enum QUARTZ_LAYER_OPTIONS : UINT32
{
    QUARTZ_LAYER_OPTIONS_NONE = 0,
    QUARTZ_LAYER_OPTIONS_INITIALIZE_FOR_CLEARTYPE = 1,
};
enum QUARTZ_LAYER_OPTIONS1 : UINT32
{
    QUARTZ_LAYER_OPTIONS1_NONE = 0,
    QUARTZ_LAYER_OPTIONS1_INITIALIZE_FROM_BACKGROUND = 1,
    QUARTZ_LAYER_OPTIONS1_IGNORE_ALPHA = 2,
};
enum QUARTZ_OPACITY_MASK_CONTENT : UINT32
{
    QUARTZ_OPACITY_MASK_CONTENT_GRAPHICS = 0,
    QUARTZ_OPACITY_MASK_CONTENT_TEXT_NATURAL = 1,
    QUARTZ_OPACITY_MASK_CONTENT_TEXT_GDI_COMPATIBLE = 2,
};
enum QUARTZ_FACTORY_TYPE : UINT32
{
    QUARTZ_FACTORY_TYPE_SINGLE_THREADED = 0,
    QUARTZ_FACTORY_TYPE_MULTI_THREADED = 1,
};
enum QUARTZ_DEBUG_LEVEL : UINT32
{
    QUARTZ_DEBUG_LEVEL_NONE = 0,
    QUARTZ_DEBUG_LEVEL_ERROR = 1,
    QUARTZ_DEBUG_LEVEL_WARNING = 2,
    QUARTZ_DEBUG_LEVEL_INFORMATION = 3,
};
struct QUARTZ_FACTORY_OPTIONS
{
    QUARTZ_DEBUG_LEVEL debugLevel;
};
enum QUARTZ_RENDER_TARGET_TYPE : UINT32
{
    QUARTZ_RENDER_TARGET_TYPE_DEFAULT = 0,
    QUARTZ_RENDER_TARGET_TYPE_SOFTWARE = 1,
    QUARTZ_RENDER_TARGET_TYPE_HARDWARE = 2,
};
enum QUARTZ_RENDER_TARGET_USAGE : UINT32
{
    QUARTZ_RENDER_TARGET_USAGE_NONE = 0,
    QUARTZ_RENDER_TARGET_USAGE_FORCE_BITMAP_REMOTING = 1,
    QUARTZ_RENDER_TARGET_USAGE_GDI_COMPATIBLE = 2,
};
enum QUARTZ_FEATURE_LEVEL : UINT32
{
    QUARTZ_FEATURE_LEVEL_DEFAULT = 0,
    QUARTZ_FEATURE_LEVEL_9 = 0x9100,
    QUARTZ_FEATURE_LEVEL_10 = 0xa000,
};
enum QUARTZ_PRESENT_OPTIONS : UINT32
{
    QUARTZ_PRESENT_OPTIONS_NONE = 0,
    QUARTZ_PRESENT_OPTIONS_RETAIN_CONTENTS = 1,
    QUARTZ_PRESENT_OPTIONS_IMMEDIATELY = 2,
};
enum QUARTZ_WINDOW_STATE : UINT32
{
    QUARTZ_WINDOW_STATE_NONE = 0,
    QUARTZ_WINDOW_STATE_OCCLUDED = 1,
};
enum QUARTZ_COMPATIBLE_RENDER_TARGET_OPTIONS : UINT32
{
    QUARTZ_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE = 0,
    QUARTZ_COMPATIBLE_RENDER_TARGET_OPTIONS_GDI_COMPATIBLE = 1,
};
enum QUARTZ_BITMAP_OPTIONS : UINT32
{
    QUARTZ_BITMAP_OPTIONS_NONE = 0,
    QUARTZ_BITMAP_OPTIONS_TARGET = 0x1,
    QUARTZ_BITMAP_OPTIONS_CANNOT_DRAW = 0x2,
    QUARTZ_BITMAP_OPTIONS_CPU_READ = 0x4,
    QUARTZ_BITMAP_OPTIONS_GDI_COMPATIBLE = 0x8,
};
constexpr QUARTZ_BITMAP_OPTIONS operator|(QUARTZ_BITMAP_OPTIONS a, QUARTZ_BITMAP_OPTIONS b)
{
    return static_cast<QUARTZ_BITMAP_OPTIONS>(static_cast<UINT32>(a) | static_cast<UINT32>(b));
}
enum QUARTZ_MAP_OPTIONS : UINT32
{
    QUARTZ_MAP_OPTIONS_NONE = 0,
    QUARTZ_MAP_OPTIONS_READ = 1,
    QUARTZ_MAP_OPTIONS_WRITE = 2,
    QUARTZ_MAP_OPTIONS_DISCARD = 4,
};
enum QUARTZ_DEVICE_CONTEXT_OPTIONS : UINT32
{
    QUARTZ_DEVICE_CONTEXT_OPTIONS_NONE = 0,
    QUARTZ_DEVICE_CONTEXT_OPTIONS_ENABLE_MULTITHREADED_OPTIMIZATIONS = 1,
};
enum QUARTZ_COMPOSITE_MODE : UINT32
{
    QUARTZ_COMPOSITE_MODE_SOURCE_OVER = 0,
    QUARTZ_COMPOSITE_MODE_DESTINATION_OVER = 1,
    QUARTZ_COMPOSITE_MODE_SOURCE_IN = 2,
    QUARTZ_COMPOSITE_MODE_DESTINATION_IN = 3,
    QUARTZ_COMPOSITE_MODE_SOURCE_OUT = 4,
    QUARTZ_COMPOSITE_MODE_DESTINATION_OUT = 5,
    QUARTZ_COMPOSITE_MODE_SOURCE_ATOP = 6,
    QUARTZ_COMPOSITE_MODE_DESTINATION_ATOP = 7,
    QUARTZ_COMPOSITE_MODE_XOR = 8,
    QUARTZ_COMPOSITE_MODE_PLUS = 9,
    QUARTZ_COMPOSITE_MODE_SOURCE_COPY = 10,
    QUARTZ_COMPOSITE_MODE_BOUNDED_SOURCE_COPY = 11,
    QUARTZ_COMPOSITE_MODE_MASK_INVERT = 12,
};
enum QUARTZ_UNIT_MODE : UINT32
{
    QUARTZ_UNIT_MODE_DIPS = 0,
    QUARTZ_UNIT_MODE_PIXELS = 1,
};
enum QUARTZ_PRIMITIVE_BLEND : UINT32
{
    QUARTZ_PRIMITIVE_BLEND_SOURCE_OVER = 0,
    QUARTZ_PRIMITIVE_BLEND_COPY = 1,
    QUARTZ_PRIMITIVE_BLEND_MIN = 2,
    QUARTZ_PRIMITIVE_BLEND_ADD = 3,
    QUARTZ_PRIMITIVE_BLEND_MAX = 4,
};
enum QUARTZ_BLEND_MODE : UINT32
{
    QUARTZ_BLEND_MODE_MULTIPLY = 0,
    QUARTZ_BLEND_MODE_SCREEN = 1,
    QUARTZ_BLEND_MODE_DARKEN = 2,
    QUARTZ_BLEND_MODE_LIGHTEN = 3,
    QUARTZ_BLEND_MODE_HUE = 20,
    QUARTZ_BLEND_MODE_SATURATION = 21,
    QUARTZ_BLEND_MODE_COLOR = 22,
    QUARTZ_BLEND_MODE_LUMINOSITY = 23,
};
enum QUARTZ_BORDER_MODE : UINT32
{
    QUARTZ_BORDER_MODE_SOFT = 0,
    QUARTZ_BORDER_MODE_HARD = 1,
};
enum QUARTZ_GAUSSIANBLUR_PROP : UINT32
{
    QUARTZ_GAUSSIANBLUR_PROP_STANDARD_DEVIATION = 0,
    QUARTZ_GAUSSIANBLUR_PROP_OPTIMIZATION = 1,
    QUARTZ_GAUSSIANBLUR_PROP_BORDER_MODE = 2,
};
enum QUARTZ_GAUSSIANBLUR_OPTIMIZATION : UINT32
{
    QUARTZ_GAUSSIANBLUR_OPTIMIZATION_SPEED = 0,
    QUARTZ_GAUSSIANBLUR_OPTIMIZATION_BALANCED = 1,
    QUARTZ_GAUSSIANBLUR_OPTIMIZATION_QUALITY = 2,
};
enum QUARTZ_PROPERTY_TYPE : UINT32
{
    QUARTZ_PROPERTY_TYPE_UNKNOWN = 0,
    QUARTZ_PROPERTY_TYPE_STRING = 1,
    QUARTZ_PROPERTY_TYPE_BOOL = 2,
    QUARTZ_PROPERTY_TYPE_UINT32 = 3,
    QUARTZ_PROPERTY_TYPE_INT32 = 4,
    QUARTZ_PROPERTY_TYPE_FLOAT = 5,
    QUARTZ_PROPERTY_TYPE_ENUM = 15,
};

struct QUARTZ_BEZIER_SEGMENT
{
    QUARTZ_POINT_2F point1;
    QUARTZ_POINT_2F point2;
    QUARTZ_POINT_2F point3;
};
struct QUARTZ_QUADRATIC_BEZIER_SEGMENT
{
    QUARTZ_POINT_2F point1;
    QUARTZ_POINT_2F point2;
};
struct QUARTZ_ARC_SEGMENT
{
    QUARTZ_POINT_2F point;
    QUARTZ_SIZE_F size;
    FLOAT rotationAngle;
    QUARTZ_SWEEP_DIRECTION sweepDirection;
    QUARTZ_ARC_SIZE arcSize;
};
struct QUARTZ_TRIANGLE
{
    QUARTZ_POINT_2F point1;
    QUARTZ_POINT_2F point2;
    QUARTZ_POINT_2F point3;
};
struct QUARTZ_ROUNDED_RECT
{
    QUARTZ_RECT_F rect;
    FLOAT radiusX;
    FLOAT radiusY;
};
struct QUARTZ_ELLIPSE
{
    QUARTZ_POINT_2F point;
    FLOAT radiusX;
    FLOAT radiusY;
};
struct QUARTZ_GRADIENT_STOP
{
    FLOAT position;
    QUARTZ_COLOR_F color;
};
struct QUARTZ_BRUSH_PROPERTIES
{
    FLOAT opacity;
    QUARTZ_MATRIX_3X2_F transform;
};
struct QUARTZ_BITMAP_BRUSH_PROPERTIES
{
    QUARTZ_EXTEND_MODE extendModeX;
    QUARTZ_EXTEND_MODE extendModeY;
    QUARTZ_BITMAP_INTERPOLATION_MODE interpolationMode;
};
struct QUARTZ_IMAGE_BRUSH_PROPERTIES
{
    QUARTZ_RECT_F sourceRectangle;
    QUARTZ_EXTEND_MODE extendModeX;
    QUARTZ_EXTEND_MODE extendModeY;
    QUARTZ_INTERPOLATION_MODE interpolationMode;
};
struct QUARTZ_STROKE_STYLE_PROPERTIES
{
    QUARTZ_CAP_STYLE startCap;
    QUARTZ_CAP_STYLE endCap;
    QUARTZ_CAP_STYLE dashCap;
    QUARTZ_LINE_JOIN lineJoin;
    FLOAT miterLimit;
    QUARTZ_DASH_STYLE dashStyle;
    FLOAT dashOffset;
};
struct QUARTZ_BITMAP_PROPERTIES
{
    QUARTZ_PIXEL_FORMAT pixelFormat;
    FLOAT dpiX;
    FLOAT dpiY;
};
struct QuartzColorContext;
struct QUARTZ_BITMAP_PROPERTIES1
{
    QUARTZ_PIXEL_FORMAT pixelFormat;
    FLOAT dpiX;
    FLOAT dpiY;
    QUARTZ_BITMAP_OPTIONS bitmapOptions;
    QuartzColorContext *colorContext;
};
struct QUARTZ_MAPPED_RECT
{
    UINT32 pitch;
    BYTE *bits;
};
struct QUARTZ_RENDER_TARGET_PROPERTIES
{
    QUARTZ_RENDER_TARGET_TYPE type;
    QUARTZ_PIXEL_FORMAT pixelFormat;
    FLOAT dpiX;
    FLOAT dpiY;
    QUARTZ_RENDER_TARGET_USAGE usage;
    QUARTZ_FEATURE_LEVEL minLevel;
};
struct QUARTZ_HWND_RENDER_TARGET_PROPERTIES
{
    HWND hwnd;
    QUARTZ_SIZE_U pixelSize;
    QUARTZ_PRESENT_OPTIONS presentOptions;
};
struct QuartzGeometry;
struct QuartzBrush;
struct QUARTZ_LAYER_PARAMETERS
{
    QUARTZ_RECT_F contentBounds;
    QuartzGeometry *geometricMask;
    QUARTZ_ANTIALIAS_MODE maskAntialiasMode;
    QUARTZ_MATRIX_3X2_F maskTransform;
    FLOAT opacity;
    QuartzBrush *opacityBrush;
    QUARTZ_LAYER_OPTIONS layerOptions;
};
struct QUARTZ_LAYER_PARAMETERS1
{
    QUARTZ_RECT_F contentBounds;
    QuartzGeometry *geometricMask;
    QUARTZ_ANTIALIAS_MODE maskAntialiasMode;
    QUARTZ_MATRIX_3X2_F maskTransform;
    FLOAT opacity;
    QuartzBrush *opacityBrush;
    QUARTZ_LAYER_OPTIONS1 layerOptions;
};
struct QUARTZ_DRAWING_STATE_DESCRIPTION
{
    QUARTZ_ANTIALIAS_MODE antialiasMode;
    QUARTZ_TEXT_ANTIALIAS_MODE textAntialiasMode;
    QUARTZ_TAG tag1;
    QUARTZ_TAG tag2;
    QUARTZ_MATRIX_3X2_F transform;
};

// SVG（QuartzSvgDocument）用到的 POD 类型
enum QUARTZ_SVG_LENGTH_UNITS : UINT32
{
    QUARTZ_SVG_LENGTH_UNITS_NUMBER = 0,
    QUARTZ_SVG_LENGTH_UNITS_PERCENTAGE = 1,
};
struct QUARTZ_SVG_LENGTH
{
    FLOAT value;
    QUARTZ_SVG_LENGTH_UNITS units;
};
struct QUARTZ_SVG_VIEWBOX
{
    FLOAT x;
    FLOAT y;
    FLOAT width;
    FLOAT height;
};
enum QUARTZ_SVG_ATTRIBUTE_POD_TYPE : UINT32
{
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_FLOAT = 0,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_COLOR = 1,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_FILL_MODE = 2,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_DISPLAY = 3,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_OVERFLOW = 4,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LINE_CAP = 5,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LINE_JOIN = 6,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_VISIBILITY = 7,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_MATRIX = 8,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_UNIT_TYPE = 9,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_EXTEND_MODE = 10,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_PRESERVE_ASPECT_RATIO = 11,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX = 12,
    QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LENGTH = 13,
};
enum QUARTZ_SVG_ATTRIBUTE_STRING_TYPE : UINT32
{
    QUARTZ_SVG_ATTRIBUTE_STRING_TYPE_SVG = 0,
    QUARTZ_SVG_ATTRIBUTE_STRING_TYPE_ID = 1,
};

// ---------------------------------------------------------------------------------------------
// 接口
// ---------------------------------------------------------------------------------------------
MSIME_COM_IID(QuartzFactory)
MSIME_COM_IID(QuartzFactory1)
MSIME_COM_IID(QuartzResource)
MSIME_COM_IID(QuartzImage)
MSIME_COM_IID(QuartzBitmap)
MSIME_COM_IID(QuartzBitmap1)
MSIME_COM_IID(QuartzColorContext)
MSIME_COM_IID(QuartzBrush)
MSIME_COM_IID(QuartzSolidColorBrush)
MSIME_COM_IID(QuartzBitmapBrush)
MSIME_COM_IID(QuartzImageBrush)
MSIME_COM_IID(QuartzStrokeStyle)
MSIME_COM_IID(QuartzGeometry)
MSIME_COM_IID(QuartzRectangleGeometry)
MSIME_COM_IID(QuartzRoundedRectangleGeometry)
MSIME_COM_IID(QuartzEllipseGeometry)
MSIME_COM_IID(QuartzPathGeometry)
MSIME_COM_IID(QuartzSimplifiedGeometrySink)
MSIME_COM_IID(QuartzGeometrySink)
MSIME_COM_IID(QuartzLayer)
MSIME_COM_IID(QuartzDrawingStateBlock)
MSIME_COM_IID(QuartzRenderTarget)
MSIME_COM_IID(QuartzBitmapRenderTarget)
MSIME_COM_IID(QuartzHwndRenderTarget)
MSIME_COM_IID(QuartzProperties)
MSIME_COM_IID(QuartzEffect)
MSIME_COM_IID(QuartzDevice)
MSIME_COM_IID(QuartzDeviceContext)
MSIME_COM_IID(QuartzDeviceContext1)
MSIME_COM_IID(QuartzDeviceContext2)
MSIME_COM_IID(QuartzDeviceContext3)
MSIME_COM_IID(QuartzDeviceContext4)
MSIME_COM_IID(QuartzDeviceContext5)
MSIME_COM_IID(QuartzSvgDocument)
MSIME_COM_IID(QuartzSvgElement)
MSIME_COM_IID(QuartzSvgAttribute)

struct CoreTextFormat;
struct CoreTextLayout;
struct CoreTextRenderingParams;
struct ImageIOBitmapSource;
struct ImageIOBitmap;
enum CORETEXT_MEASURING_MODE : UINT32;

struct QuartzResource : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual void STDMETHODCALLTYPE GetFactory(QuartzFactory **factory) const = 0;
};

struct QuartzImage : public QuartzResource
{
    using MsimeParent = QuartzResource;
};

struct QuartzColorContext : public QuartzResource
{
    using MsimeParent = QuartzResource;
};

struct QuartzRenderTarget;

struct QuartzBitmap : public QuartzImage
{
    using MsimeParent = QuartzImage;
    virtual QUARTZ_SIZE_F STDMETHODCALLTYPE GetSize() const = 0;
    virtual QUARTZ_SIZE_U STDMETHODCALLTYPE GetPixelSize() const = 0;
    virtual QUARTZ_PIXEL_FORMAT STDMETHODCALLTYPE GetPixelFormat() const = 0;
    virtual void STDMETHODCALLTYPE GetDpi(FLOAT *dpiX, FLOAT *dpiY) const = 0;
    virtual HRESULT STDMETHODCALLTYPE CopyFromBitmap(const QUARTZ_POINT_2U *destPoint, QuartzBitmap *bitmap,
                                                     const QUARTZ_RECT_U *srcRect) = 0;
    virtual HRESULT STDMETHODCALLTYPE CopyFromRenderTarget(const QUARTZ_POINT_2U *destPoint,
                                                           QuartzRenderTarget *renderTarget,
                                                           const QUARTZ_RECT_U *srcRect) = 0;
    virtual HRESULT STDMETHODCALLTYPE CopyFromMemory(const QUARTZ_RECT_U *dstRect, const void *srcData,
                                                     UINT32 pitch) = 0;
};

struct QuartzBitmap1 : public QuartzBitmap
{
    using MsimeParent = QuartzBitmap;
    virtual void STDMETHODCALLTYPE GetColorContext(QuartzColorContext **colorContext) const = 0;
    virtual QUARTZ_BITMAP_OPTIONS STDMETHODCALLTYPE GetOptions() const = 0;
    virtual HRESULT STDMETHODCALLTYPE Map(QUARTZ_MAP_OPTIONS options, QUARTZ_MAPPED_RECT *mappedRect) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unmap() = 0;
};

struct QuartzBrush : public QuartzResource
{
    using MsimeParent = QuartzResource;
    virtual void STDMETHODCALLTYPE SetOpacity(FLOAT opacity) = 0;
    virtual void STDMETHODCALLTYPE SetTransform(const QUARTZ_MATRIX_3X2_F *transform) = 0;
    virtual FLOAT STDMETHODCALLTYPE GetOpacity() const = 0;
    virtual void STDMETHODCALLTYPE GetTransform(QUARTZ_MATRIX_3X2_F *transform) const = 0;
    void SetTransform(const QUARTZ_MATRIX_3X2_F &transform)
    {
        SetTransform(&transform);
    }
};

struct QuartzSolidColorBrush : public QuartzBrush
{
    using MsimeParent = QuartzBrush;
    virtual void STDMETHODCALLTYPE SetColor(const QUARTZ_COLOR_F *color) = 0;
    virtual QUARTZ_COLOR_F STDMETHODCALLTYPE GetColor() const = 0;
    void SetColor(const QUARTZ_COLOR_F &color)
    {
        SetColor(&color);
    }
};

struct QuartzBitmapBrush : public QuartzBrush
{
    using MsimeParent = QuartzBrush;
    virtual void STDMETHODCALLTYPE SetExtendModeX(QUARTZ_EXTEND_MODE extendModeX) = 0;
    virtual void STDMETHODCALLTYPE SetExtendModeY(QUARTZ_EXTEND_MODE extendModeY) = 0;
    virtual void STDMETHODCALLTYPE SetInterpolationMode(QUARTZ_BITMAP_INTERPOLATION_MODE interpolationMode) = 0;
    virtual void STDMETHODCALLTYPE SetBitmap(QuartzBitmap *bitmap) = 0;
    virtual QUARTZ_EXTEND_MODE STDMETHODCALLTYPE GetExtendModeX() const = 0;
    virtual QUARTZ_EXTEND_MODE STDMETHODCALLTYPE GetExtendModeY() const = 0;
    virtual QUARTZ_BITMAP_INTERPOLATION_MODE STDMETHODCALLTYPE GetInterpolationMode() const = 0;
    virtual void STDMETHODCALLTYPE GetBitmap(QuartzBitmap **bitmap) const = 0;
};

struct QuartzImageBrush : public QuartzBrush
{
    using MsimeParent = QuartzBrush;
    virtual void STDMETHODCALLTYPE SetImage(QuartzImage *image) = 0;
    virtual void STDMETHODCALLTYPE SetExtendModeX(QUARTZ_EXTEND_MODE extendModeX) = 0;
    virtual void STDMETHODCALLTYPE SetExtendModeY(QUARTZ_EXTEND_MODE extendModeY) = 0;
    virtual void STDMETHODCALLTYPE SetInterpolationMode(QUARTZ_INTERPOLATION_MODE interpolationMode) = 0;
    virtual void STDMETHODCALLTYPE SetSourceRectangle(const QUARTZ_RECT_F *sourceRectangle) = 0;
    virtual void STDMETHODCALLTYPE GetImage(QuartzImage **image) const = 0;
    virtual QUARTZ_EXTEND_MODE STDMETHODCALLTYPE GetExtendModeX() const = 0;
    virtual QUARTZ_EXTEND_MODE STDMETHODCALLTYPE GetExtendModeY() const = 0;
    virtual QUARTZ_INTERPOLATION_MODE STDMETHODCALLTYPE GetInterpolationMode() const = 0;
    virtual void STDMETHODCALLTYPE GetSourceRectangle(QUARTZ_RECT_F *sourceRectangle) const = 0;
};

struct QuartzStrokeStyle : public QuartzResource
{
    using MsimeParent = QuartzResource;
    virtual QUARTZ_CAP_STYLE STDMETHODCALLTYPE GetStartCap() const = 0;
    virtual QUARTZ_CAP_STYLE STDMETHODCALLTYPE GetEndCap() const = 0;
    virtual QUARTZ_CAP_STYLE STDMETHODCALLTYPE GetDashCap() const = 0;
    virtual FLOAT STDMETHODCALLTYPE GetMiterLimit() const = 0;
    virtual QUARTZ_LINE_JOIN STDMETHODCALLTYPE GetLineJoin() const = 0;
    virtual FLOAT STDMETHODCALLTYPE GetDashOffset() const = 0;
    virtual QUARTZ_DASH_STYLE STDMETHODCALLTYPE GetDashStyle() const = 0;
    virtual UINT32 STDMETHODCALLTYPE GetDashesCount() const = 0;
    virtual void STDMETHODCALLTYPE GetDashes(FLOAT *dashes, UINT32 dashesCount) const = 0;
};

struct QuartzSimplifiedGeometrySink : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual void STDMETHODCALLTYPE SetFillMode(QUARTZ_FILL_MODE fillMode) = 0;
    virtual void STDMETHODCALLTYPE SetSegmentFlags(QUARTZ_PATH_SEGMENT vertexFlags) = 0;
    virtual void STDMETHODCALLTYPE BeginFigure(QUARTZ_POINT_2F startPoint, QUARTZ_FIGURE_BEGIN figureBegin) = 0;
    virtual void STDMETHODCALLTYPE AddLines(const QUARTZ_POINT_2F *points, UINT32 pointsCount) = 0;
    virtual void STDMETHODCALLTYPE AddBeziers(const QUARTZ_BEZIER_SEGMENT *beziers, UINT32 beziersCount) = 0;
    virtual void STDMETHODCALLTYPE EndFigure(QUARTZ_FIGURE_END figureEnd) = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

struct QuartzGeometrySink : public QuartzSimplifiedGeometrySink
{
    using MsimeParent = QuartzSimplifiedGeometrySink;
    virtual void STDMETHODCALLTYPE AddLine(QUARTZ_POINT_2F point) = 0;
    virtual void STDMETHODCALLTYPE AddBezier(const QUARTZ_BEZIER_SEGMENT *bezier) = 0;
    virtual void STDMETHODCALLTYPE AddQuadraticBezier(const QUARTZ_QUADRATIC_BEZIER_SEGMENT *bezier) = 0;
    virtual void STDMETHODCALLTYPE AddQuadraticBeziers(const QUARTZ_QUADRATIC_BEZIER_SEGMENT *beziers,
                                                       UINT32 beziersCount) = 0;
    virtual void STDMETHODCALLTYPE AddArc(const QUARTZ_ARC_SEGMENT *arc) = 0;
    void AddBezier(const QUARTZ_BEZIER_SEGMENT &bezier)
    {
        AddBezier(&bezier);
    }
    void AddQuadraticBezier(const QUARTZ_QUADRATIC_BEZIER_SEGMENT &bezier)
    {
        AddQuadraticBezier(&bezier);
    }
    void AddArc(const QUARTZ_ARC_SEGMENT &arc)
    {
        AddArc(&arc);
    }
};

#define QUARTZ_DEFAULT_FLATTENING_TOLERANCE (0.25f)

struct QuartzGeometry : public QuartzResource
{
    using MsimeParent = QuartzResource;
    virtual HRESULT STDMETHODCALLTYPE GetBounds(const QUARTZ_MATRIX_3X2_F *worldTransform, QUARTZ_RECT_F *bounds) const = 0;
    virtual HRESULT STDMETHODCALLTYPE GetWidenedBounds(FLOAT strokeWidth, QuartzStrokeStyle *strokeStyle,
                                                       const QUARTZ_MATRIX_3X2_F *worldTransform,
                                                       FLOAT flatteningTolerance, QUARTZ_RECT_F *bounds) const = 0;
    virtual HRESULT STDMETHODCALLTYPE StrokeContainsPoint(QUARTZ_POINT_2F point, FLOAT strokeWidth,
                                                          QuartzStrokeStyle *strokeStyle,
                                                          const QUARTZ_MATRIX_3X2_F *worldTransform,
                                                          FLOAT flatteningTolerance, BOOL *contains) const = 0;
    virtual HRESULT STDMETHODCALLTYPE FillContainsPoint(QUARTZ_POINT_2F point, const QUARTZ_MATRIX_3X2_F *worldTransform,
                                                        FLOAT flatteningTolerance, BOOL *contains) const = 0;
    virtual HRESULT STDMETHODCALLTYPE CompareWithGeometry(QuartzGeometry *inputGeometry,
                                                          const QUARTZ_MATRIX_3X2_F *inputGeometryTransform,
                                                          FLOAT flatteningTolerance,
                                                          QUARTZ_GEOMETRY_RELATION *relation) const = 0;
    virtual HRESULT STDMETHODCALLTYPE Simplify(QUARTZ_GEOMETRY_SIMPLIFICATION_OPTION simplificationOption,
                                               const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT flatteningTolerance,
                                               QuartzSimplifiedGeometrySink *geometrySink) const = 0;
    virtual HRESULT STDMETHODCALLTYPE CombineWithGeometry(QuartzGeometry *inputGeometry, QUARTZ_COMBINE_MODE combineMode,
                                                          const QUARTZ_MATRIX_3X2_F *inputGeometryTransform,
                                                          FLOAT flatteningTolerance,
                                                          QuartzSimplifiedGeometrySink *geometrySink) const = 0;
    virtual HRESULT STDMETHODCALLTYPE Outline(const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT flatteningTolerance,
                                              QuartzSimplifiedGeometrySink *geometrySink) const = 0;
    virtual HRESULT STDMETHODCALLTYPE ComputeArea(const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT flatteningTolerance,
                                                  FLOAT *area) const = 0;
    virtual HRESULT STDMETHODCALLTYPE ComputeLength(const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT flatteningTolerance,
                                                    FLOAT *length) const = 0;
    virtual HRESULT STDMETHODCALLTYPE Widen(FLOAT strokeWidth, QuartzStrokeStyle *strokeStyle,
                                            const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT flatteningTolerance,
                                            QuartzSimplifiedGeometrySink *geometrySink) const = 0;

    HRESULT GetBounds(const QUARTZ_MATRIX_3X2_F &worldTransform, QUARTZ_RECT_F *bounds) const
    {
        return GetBounds(&worldTransform, bounds);
    }
    HRESULT FillContainsPoint(QUARTZ_POINT_2F point, const QUARTZ_MATRIX_3X2_F *worldTransform, BOOL *contains) const
    {
        return FillContainsPoint(point, worldTransform, QUARTZ_DEFAULT_FLATTENING_TOLERANCE, contains);
    }
    HRESULT FillContainsPoint(QUARTZ_POINT_2F point, const QUARTZ_MATRIX_3X2_F &worldTransform, BOOL *contains) const
    {
        return FillContainsPoint(point, &worldTransform, QUARTZ_DEFAULT_FLATTENING_TOLERANCE, contains);
    }
    HRESULT CombineWithGeometry(QuartzGeometry *inputGeometry, QUARTZ_COMBINE_MODE combineMode,
                                const QUARTZ_MATRIX_3X2_F *inputGeometryTransform,
                                QuartzSimplifiedGeometrySink *geometrySink) const
    {
        return CombineWithGeometry(inputGeometry, combineMode, inputGeometryTransform,
                                   QUARTZ_DEFAULT_FLATTENING_TOLERANCE, geometrySink);
    }
    HRESULT CombineWithGeometry(QuartzGeometry *inputGeometry, QUARTZ_COMBINE_MODE combineMode,
                                const QUARTZ_MATRIX_3X2_F &inputGeometryTransform,
                                QuartzSimplifiedGeometrySink *geometrySink) const
    {
        return CombineWithGeometry(inputGeometry, combineMode, &inputGeometryTransform,
                                   QUARTZ_DEFAULT_FLATTENING_TOLERANCE, geometrySink);
    }
};

struct QuartzRectangleGeometry : public QuartzGeometry
{
    using MsimeParent = QuartzGeometry;
    virtual void STDMETHODCALLTYPE GetRect(QUARTZ_RECT_F *rect) const = 0;
};

struct QuartzRoundedRectangleGeometry : public QuartzGeometry
{
    using MsimeParent = QuartzGeometry;
    virtual void STDMETHODCALLTYPE GetRoundedRect(QUARTZ_ROUNDED_RECT *roundedRect) const = 0;
};

struct QuartzEllipseGeometry : public QuartzGeometry
{
    using MsimeParent = QuartzGeometry;
    virtual void STDMETHODCALLTYPE GetEllipse(QUARTZ_ELLIPSE *ellipse) const = 0;
};

struct QuartzPathGeometry : public QuartzGeometry
{
    using MsimeParent = QuartzGeometry;
    virtual HRESULT STDMETHODCALLTYPE Open(QuartzGeometrySink **geometrySink) = 0;
    virtual HRESULT STDMETHODCALLTYPE Stream(QuartzGeometrySink *geometrySink) const = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSegmentCount(UINT32 *count) const = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFigureCount(UINT32 *count) const = 0;
};

struct QuartzLayer : public QuartzResource
{
    using MsimeParent = QuartzResource;
    virtual QUARTZ_SIZE_F STDMETHODCALLTYPE GetSize() const = 0;
};

struct QuartzDrawingStateBlock : public QuartzResource
{
    using MsimeParent = QuartzResource;
};

struct QuartzRenderTarget : public QuartzResource
{
    using MsimeParent = QuartzResource;

    virtual HRESULT STDMETHODCALLTYPE CreateBitmap(QUARTZ_SIZE_U size, const void *srcData, UINT32 pitch,
                                                   const QUARTZ_BITMAP_PROPERTIES *bitmapProperties,
                                                   QuartzBitmap **bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateBitmapFromImageIOBitmap(ImageIOBitmapSource *wicBitmapSource,
                                                                const QUARTZ_BITMAP_PROPERTIES *bitmapProperties,
                                                                QuartzBitmap **bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSharedBitmap(REFIID riid, void *data,
                                                         const QUARTZ_BITMAP_PROPERTIES *bitmapProperties,
                                                         QuartzBitmap **bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateBitmapBrush(QuartzBitmap *bitmap,
                                                        const QUARTZ_BITMAP_BRUSH_PROPERTIES *bitmapBrushProperties,
                                                        const QUARTZ_BRUSH_PROPERTIES *brushProperties,
                                                        QuartzBitmapBrush **bitmapBrush) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSolidColorBrush(const QUARTZ_COLOR_F *color,
                                                            const QUARTZ_BRUSH_PROPERTIES *brushProperties,
                                                            QuartzSolidColorBrush **solidColorBrush) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateCompatibleRenderTarget(const QUARTZ_SIZE_F *desiredSize,
                                                                   const QUARTZ_SIZE_U *desiredPixelSize,
                                                                   const QUARTZ_PIXEL_FORMAT *desiredFormat,
                                                                   QUARTZ_COMPATIBLE_RENDER_TARGET_OPTIONS options,
                                                                   QuartzBitmapRenderTarget **bitmapRenderTarget) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateLayer(const QUARTZ_SIZE_F *size, QuartzLayer **layer) = 0;
    virtual void STDMETHODCALLTYPE DrawLine(QUARTZ_POINT_2F point0, QUARTZ_POINT_2F point1, QuartzBrush *brush,
                                            FLOAT strokeWidth = 1.0f, QuartzStrokeStyle *strokeStyle = nullptr) = 0;
    virtual void STDMETHODCALLTYPE DrawRectangle(const QUARTZ_RECT_F *rect, QuartzBrush *brush, FLOAT strokeWidth = 1.0f,
                                                 QuartzStrokeStyle *strokeStyle = nullptr) = 0;
    virtual void STDMETHODCALLTYPE FillRectangle(const QUARTZ_RECT_F *rect, QuartzBrush *brush) = 0;
    virtual void STDMETHODCALLTYPE DrawRoundedRectangle(const QUARTZ_ROUNDED_RECT *roundedRect, QuartzBrush *brush,
                                                        FLOAT strokeWidth = 1.0f,
                                                        QuartzStrokeStyle *strokeStyle = nullptr) = 0;
    virtual void STDMETHODCALLTYPE FillRoundedRectangle(const QUARTZ_ROUNDED_RECT *roundedRect, QuartzBrush *brush) = 0;
    virtual void STDMETHODCALLTYPE DrawEllipse(const QUARTZ_ELLIPSE *ellipse, QuartzBrush *brush, FLOAT strokeWidth = 1.0f,
                                               QuartzStrokeStyle *strokeStyle = nullptr) = 0;
    virtual void STDMETHODCALLTYPE FillEllipse(const QUARTZ_ELLIPSE *ellipse, QuartzBrush *brush) = 0;
    virtual void STDMETHODCALLTYPE DrawGeometry(QuartzGeometry *geometry, QuartzBrush *brush, FLOAT strokeWidth = 1.0f,
                                                QuartzStrokeStyle *strokeStyle = nullptr) = 0;
    virtual void STDMETHODCALLTYPE FillGeometry(QuartzGeometry *geometry, QuartzBrush *brush,
                                                QuartzBrush *opacityBrush = nullptr) = 0;
    virtual void STDMETHODCALLTYPE FillOpacityMask(QuartzBitmap *opacityMask, QuartzBrush *brush,
                                                   QUARTZ_OPACITY_MASK_CONTENT content,
                                                   const QUARTZ_RECT_F *destinationRectangle = nullptr,
                                                   const QUARTZ_RECT_F *sourceRectangle = nullptr) = 0;
    virtual void STDMETHODCALLTYPE DrawBitmap(
        QuartzBitmap *bitmap, const QUARTZ_RECT_F *destinationRectangle = nullptr, FLOAT opacity = 1.0f,
        QUARTZ_BITMAP_INTERPOLATION_MODE interpolationMode = QUARTZ_BITMAP_INTERPOLATION_MODE_LINEAR,
        const QUARTZ_RECT_F *sourceRectangle = nullptr) = 0;
    virtual void STDMETHODCALLTYPE DrawText(const WCHAR *string, UINT32 stringLength, CoreTextFormat *textFormat,
                                            const QUARTZ_RECT_F *layoutRect, QuartzBrush *defaultFillBrush,
                                            QUARTZ_DRAW_TEXT_OPTIONS options = QUARTZ_DRAW_TEXT_OPTIONS_NONE,
                                            CORETEXT_MEASURING_MODE measuringMode = static_cast<CORETEXT_MEASURING_MODE>(0)) = 0;
    virtual void STDMETHODCALLTYPE DrawTextLayout(QUARTZ_POINT_2F origin, CoreTextLayout *textLayout,
                                                  QuartzBrush *defaultFillBrush,
                                                  QUARTZ_DRAW_TEXT_OPTIONS options = QUARTZ_DRAW_TEXT_OPTIONS_NONE) = 0;
    virtual void STDMETHODCALLTYPE SetTransform(const QUARTZ_MATRIX_3X2_F *transform) = 0;
    virtual void STDMETHODCALLTYPE GetTransform(QUARTZ_MATRIX_3X2_F *transform) const = 0;
    virtual void STDMETHODCALLTYPE SetAntialiasMode(QUARTZ_ANTIALIAS_MODE antialiasMode) = 0;
    virtual QUARTZ_ANTIALIAS_MODE STDMETHODCALLTYPE GetAntialiasMode() const = 0;
    virtual void STDMETHODCALLTYPE SetTextAntialiasMode(QUARTZ_TEXT_ANTIALIAS_MODE textAntialiasMode) = 0;
    virtual QUARTZ_TEXT_ANTIALIAS_MODE STDMETHODCALLTYPE GetTextAntialiasMode() const = 0;
    virtual void STDMETHODCALLTYPE SetTextRenderingParams(CoreTextRenderingParams *textRenderingParams = nullptr) = 0;
    virtual void STDMETHODCALLTYPE GetTextRenderingParams(CoreTextRenderingParams **textRenderingParams) const = 0;
    virtual void STDMETHODCALLTYPE SetTags(QUARTZ_TAG tag1, QUARTZ_TAG tag2) = 0;
    virtual void STDMETHODCALLTYPE GetTags(QUARTZ_TAG *tag1 = nullptr, QUARTZ_TAG *tag2 = nullptr) const = 0;
    virtual void STDMETHODCALLTYPE PushLayer(const QUARTZ_LAYER_PARAMETERS *layerParameters, QuartzLayer *layer) = 0;
    virtual void STDMETHODCALLTYPE PopLayer() = 0;
    virtual HRESULT STDMETHODCALLTYPE Flush(QUARTZ_TAG *tag1 = nullptr, QUARTZ_TAG *tag2 = nullptr) = 0;
    virtual void STDMETHODCALLTYPE SaveDrawingState(QuartzDrawingStateBlock *drawingStateBlock) const = 0;
    virtual void STDMETHODCALLTYPE RestoreDrawingState(QuartzDrawingStateBlock *drawingStateBlock) = 0;
    virtual void STDMETHODCALLTYPE PushAxisAlignedClip(const QUARTZ_RECT_F *clipRect,
                                                       QUARTZ_ANTIALIAS_MODE antialiasMode) = 0;
    virtual void STDMETHODCALLTYPE PopAxisAlignedClip() = 0;
    virtual void STDMETHODCALLTYPE Clear(const QUARTZ_COLOR_F *clearColor = nullptr) = 0;
    virtual void STDMETHODCALLTYPE BeginDraw() = 0;
    virtual HRESULT STDMETHODCALLTYPE EndDraw(QUARTZ_TAG *tag1 = nullptr, QUARTZ_TAG *tag2 = nullptr) = 0;
    virtual QUARTZ_PIXEL_FORMAT STDMETHODCALLTYPE GetPixelFormat() const = 0;
    virtual void STDMETHODCALLTYPE SetDpi(FLOAT dpiX, FLOAT dpiY) = 0;
    virtual void STDMETHODCALLTYPE GetDpi(FLOAT *dpiX, FLOAT *dpiY) const = 0;
    virtual QUARTZ_SIZE_F STDMETHODCALLTYPE GetSize() const = 0;
    virtual QUARTZ_SIZE_U STDMETHODCALLTYPE GetPixelSize() const = 0;
    virtual UINT32 STDMETHODCALLTYPE GetMaximumBitmapSize() const = 0;
    virtual BOOL STDMETHODCALLTYPE IsSupported(const QUARTZ_RENDER_TARGET_PROPERTIES *renderTargetProperties) const = 0;

    // C++ 便捷重载（引用参数版本）
    HRESULT CreateBitmap(QUARTZ_SIZE_U size, const void *srcData, UINT32 pitch,
                         const QUARTZ_BITMAP_PROPERTIES &bitmapProperties, QuartzBitmap **bitmap)
    {
        return CreateBitmap(size, srcData, pitch, &bitmapProperties, bitmap);
    }
    HRESULT CreateBitmap(QUARTZ_SIZE_U size, const QUARTZ_BITMAP_PROPERTIES &bitmapProperties, QuartzBitmap **bitmap)
    {
        return CreateBitmap(size, nullptr, 0, &bitmapProperties, bitmap);
    }
    HRESULT CreateBitmapFromImageIOBitmap(ImageIOBitmapSource *wicBitmapSource, QuartzBitmap **bitmap)
    {
        return CreateBitmapFromImageIOBitmap(wicBitmapSource, nullptr, bitmap);
    }
    HRESULT CreateBitmapFromImageIOBitmap(ImageIOBitmapSource *wicBitmapSource,
                                      const QUARTZ_BITMAP_PROPERTIES &bitmapProperties, QuartzBitmap **bitmap)
    {
        return CreateBitmapFromImageIOBitmap(wicBitmapSource, &bitmapProperties, bitmap);
    }
    HRESULT CreateBitmapBrush(QuartzBitmap *bitmap, QuartzBitmapBrush **bitmapBrush)
    {
        return CreateBitmapBrush(bitmap, nullptr, nullptr, bitmapBrush);
    }
    HRESULT CreateBitmapBrush(QuartzBitmap *bitmap, const QUARTZ_BITMAP_BRUSH_PROPERTIES &bitmapBrushProperties,
                              QuartzBitmapBrush **bitmapBrush)
    {
        return CreateBitmapBrush(bitmap, &bitmapBrushProperties, nullptr, bitmapBrush);
    }
    HRESULT CreateSolidColorBrush(const QUARTZ_COLOR_F &color, QuartzSolidColorBrush **solidColorBrush)
    {
        return CreateSolidColorBrush(&color, nullptr, solidColorBrush);
    }
    HRESULT CreateSolidColorBrush(const QUARTZ_COLOR_F &color, const QUARTZ_BRUSH_PROPERTIES &brushProperties,
                                  QuartzSolidColorBrush **solidColorBrush)
    {
        return CreateSolidColorBrush(&color, &brushProperties, solidColorBrush);
    }
    HRESULT CreateCompatibleRenderTarget(QuartzBitmapRenderTarget **bitmapRenderTarget)
    {
        return CreateCompatibleRenderTarget(nullptr, nullptr, nullptr, QUARTZ_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
                                            bitmapRenderTarget);
    }
    HRESULT CreateCompatibleRenderTarget(QUARTZ_SIZE_F desiredSize, QuartzBitmapRenderTarget **bitmapRenderTarget)
    {
        return CreateCompatibleRenderTarget(&desiredSize, nullptr, nullptr, QUARTZ_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE,
                                            bitmapRenderTarget);
    }
    HRESULT CreateCompatibleRenderTarget(QUARTZ_SIZE_F desiredSize, QUARTZ_SIZE_U desiredPixelSize,
                                         QuartzBitmapRenderTarget **bitmapRenderTarget)
    {
        return CreateCompatibleRenderTarget(&desiredSize, &desiredPixelSize, nullptr,
                                            QUARTZ_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, bitmapRenderTarget);
    }
    HRESULT CreateCompatibleRenderTarget(QUARTZ_SIZE_F desiredSize, QUARTZ_SIZE_U desiredPixelSize,
                                         QUARTZ_PIXEL_FORMAT desiredFormat,
                                         QuartzBitmapRenderTarget **bitmapRenderTarget)
    {
        return CreateCompatibleRenderTarget(&desiredSize, &desiredPixelSize, &desiredFormat,
                                            QUARTZ_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, bitmapRenderTarget);
    }
    HRESULT CreateLayer(QUARTZ_SIZE_F size, QuartzLayer **layer)
    {
        return CreateLayer(&size, layer);
    }
    HRESULT CreateLayer(QuartzLayer **layer)
    {
        return CreateLayer(nullptr, layer);
    }
    void DrawRectangle(const QUARTZ_RECT_F &rect, QuartzBrush *brush, FLOAT strokeWidth = 1.0f,
                       QuartzStrokeStyle *strokeStyle = nullptr)
    {
        DrawRectangle(&rect, brush, strokeWidth, strokeStyle);
    }
    void FillRectangle(const QUARTZ_RECT_F &rect, QuartzBrush *brush)
    {
        FillRectangle(&rect, brush);
    }
    void DrawRoundedRectangle(const QUARTZ_ROUNDED_RECT &roundedRect, QuartzBrush *brush, FLOAT strokeWidth = 1.0f,
                              QuartzStrokeStyle *strokeStyle = nullptr)
    {
        DrawRoundedRectangle(&roundedRect, brush, strokeWidth, strokeStyle);
    }
    void FillRoundedRectangle(const QUARTZ_ROUNDED_RECT &roundedRect, QuartzBrush *brush)
    {
        FillRoundedRectangle(&roundedRect, brush);
    }
    void DrawEllipse(const QUARTZ_ELLIPSE &ellipse, QuartzBrush *brush, FLOAT strokeWidth = 1.0f,
                     QuartzStrokeStyle *strokeStyle = nullptr)
    {
        DrawEllipse(&ellipse, brush, strokeWidth, strokeStyle);
    }
    void FillEllipse(const QUARTZ_ELLIPSE &ellipse, QuartzBrush *brush)
    {
        FillEllipse(&ellipse, brush);
    }
    void FillOpacityMask(QuartzBitmap *opacityMask, QuartzBrush *brush, QUARTZ_OPACITY_MASK_CONTENT content,
                         const QUARTZ_RECT_F &destinationRectangle, const QUARTZ_RECT_F &sourceRectangle)
    {
        FillOpacityMask(opacityMask, brush, content, &destinationRectangle, &sourceRectangle);
    }
    void DrawBitmap(QuartzBitmap *bitmap, const QUARTZ_RECT_F &destinationRectangle, FLOAT opacity = 1.0f,
                    QUARTZ_BITMAP_INTERPOLATION_MODE interpolationMode = QUARTZ_BITMAP_INTERPOLATION_MODE_LINEAR,
                    const QUARTZ_RECT_F *sourceRectangle = nullptr)
    {
        DrawBitmap(bitmap, &destinationRectangle, opacity, interpolationMode, sourceRectangle);
    }
    void DrawBitmap(QuartzBitmap *bitmap, const QUARTZ_RECT_F &destinationRectangle, FLOAT opacity,
                    QUARTZ_BITMAP_INTERPOLATION_MODE interpolationMode, const QUARTZ_RECT_F &sourceRectangle)
    {
        DrawBitmap(bitmap, &destinationRectangle, opacity, interpolationMode, &sourceRectangle);
    }
    void DrawText(const WCHAR *string, UINT32 stringLength, CoreTextFormat *textFormat,
                  const QUARTZ_RECT_F &layoutRect, QuartzBrush *defaultFillBrush,
                  QUARTZ_DRAW_TEXT_OPTIONS options = QUARTZ_DRAW_TEXT_OPTIONS_NONE,
                  CORETEXT_MEASURING_MODE measuringMode = static_cast<CORETEXT_MEASURING_MODE>(0))
    {
        DrawText(string, stringLength, textFormat, &layoutRect, defaultFillBrush, options, measuringMode);
    }
    // Windows 的 UNICODE 宏把 DrawText 写成 DrawTextW，参考实现两种都在用。
    void DrawTextW(const WCHAR *string, UINT32 stringLength, CoreTextFormat *textFormat,
                   const QUARTZ_RECT_F *layoutRect, QuartzBrush *defaultFillBrush,
                   QUARTZ_DRAW_TEXT_OPTIONS options = QUARTZ_DRAW_TEXT_OPTIONS_NONE,
                   CORETEXT_MEASURING_MODE measuringMode = static_cast<CORETEXT_MEASURING_MODE>(0))
    {
        DrawText(string, stringLength, textFormat, layoutRect, defaultFillBrush, options, measuringMode);
    }
    void DrawTextW(const WCHAR *string, UINT32 stringLength, CoreTextFormat *textFormat,
                   const QUARTZ_RECT_F &layoutRect, QuartzBrush *defaultFillBrush,
                   QUARTZ_DRAW_TEXT_OPTIONS options = QUARTZ_DRAW_TEXT_OPTIONS_NONE,
                   CORETEXT_MEASURING_MODE measuringMode = static_cast<CORETEXT_MEASURING_MODE>(0))
    {
        DrawText(string, stringLength, textFormat, &layoutRect, defaultFillBrush, options, measuringMode);
    }
    void SetTransform(const QUARTZ_MATRIX_3X2_F &transform)
    {
        SetTransform(&transform);
    }
    void PushLayer(const QUARTZ_LAYER_PARAMETERS &layerParameters, QuartzLayer *layer)
    {
        PushLayer(&layerParameters, layer);
    }
    void PushAxisAlignedClip(const QUARTZ_RECT_F &clipRect, QUARTZ_ANTIALIAS_MODE antialiasMode)
    {
        PushAxisAlignedClip(&clipRect, antialiasMode);
    }
    void Clear(const QUARTZ_COLOR_F &clearColor)
    {
        Clear(&clearColor);
    }
    BOOL IsSupported(const QUARTZ_RENDER_TARGET_PROPERTIES &renderTargetProperties) const
    {
        return IsSupported(&renderTargetProperties);
    }
};

struct QuartzBitmapRenderTarget : public QuartzRenderTarget
{
    using MsimeParent = QuartzRenderTarget;
    virtual HRESULT STDMETHODCALLTYPE GetBitmap(QuartzBitmap **bitmap) = 0;
};

struct QuartzHwndRenderTarget : public QuartzRenderTarget
{
    using MsimeParent = QuartzRenderTarget;
    virtual QUARTZ_WINDOW_STATE STDMETHODCALLTYPE CheckWindowState() = 0;
    virtual HRESULT STDMETHODCALLTYPE Resize(const QUARTZ_SIZE_U *pixelSize) = 0;
    virtual HWND STDMETHODCALLTYPE GetHwnd() const = 0;
    HRESULT Resize(const QUARTZ_SIZE_U &pixelSize)
    {
        return Resize(&pixelSize);
    }
};

struct QuartzProperties : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual UINT32 STDMETHODCALLTYPE GetPropertyCount() const = 0;
    virtual HRESULT STDMETHODCALLTYPE SetValue(UINT32 index, QUARTZ_PROPERTY_TYPE type, const BYTE *data,
                                               UINT32 dataSize) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetValue(UINT32 index, QUARTZ_PROPERTY_TYPE type, BYTE *data,
                                               UINT32 dataSize) const = 0;

    template <class T, class U>
    HRESULT SetValue(U index, const T &value)
    {
        return SetValue(static_cast<UINT32>(index), QUARTZ_PROPERTY_TYPE_UNKNOWN, reinterpret_cast<const BYTE *>(&value),
                        sizeof(value));
    }
    template <class T, class U>
    HRESULT GetValue(U index, T *value) const
    {
        return GetValue(static_cast<UINT32>(index), QUARTZ_PROPERTY_TYPE_UNKNOWN, reinterpret_cast<BYTE *>(value),
                        sizeof(*value));
    }
};

struct QuartzEffect : public QuartzProperties
{
    using MsimeParent = QuartzProperties;
    virtual void STDMETHODCALLTYPE SetInput(UINT32 index, QuartzImage *input, BOOL invalidate = TRUE) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetInputCount(UINT32 inputCount) = 0;
    virtual void STDMETHODCALLTYPE GetInput(UINT32 index, QuartzImage **input) const = 0;
    virtual UINT32 STDMETHODCALLTYPE GetInputCount() const = 0;
    virtual void STDMETHODCALLTYPE GetOutput(QuartzImage **outputImage) const = 0;
};

struct QuartzDevice : public QuartzResource
{
    using MsimeParent = QuartzResource;
};

struct QuartzDeviceContext : public QuartzRenderTarget
{
    using MsimeParent = QuartzRenderTarget;
    using QuartzRenderTarget::CreateBitmap;
    using QuartzRenderTarget::CreateBitmapFromImageIOBitmap;

    virtual HRESULT STDMETHODCALLTYPE CreateBitmap(QUARTZ_SIZE_U size, const void *sourceData, UINT32 pitch,
                                                   const QUARTZ_BITMAP_PROPERTIES1 *bitmapProperties,
                                                   QuartzBitmap1 **bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateBitmapFromImageIOBitmap(ImageIOBitmapSource *wicBitmapSource,
                                                                const QUARTZ_BITMAP_PROPERTIES1 *bitmapProperties,
                                                                QuartzBitmap1 **bitmap) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateEffect(REFCLSID effectId, QuartzEffect **effect) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateImageBrush(QuartzImage *image,
                                                       const QUARTZ_IMAGE_BRUSH_PROPERTIES *imageBrushProperties,
                                                       const QUARTZ_BRUSH_PROPERTIES *brushProperties,
                                                       QuartzImageBrush **imageBrush) = 0;
    virtual void STDMETHODCALLTYPE GetDevice(QuartzDevice **device) const = 0;
    virtual void STDMETHODCALLTYPE SetTarget(QuartzImage *image) = 0;
    virtual void STDMETHODCALLTYPE GetTarget(QuartzImage **image) const = 0;
    virtual void STDMETHODCALLTYPE SetPrimitiveBlend(QUARTZ_PRIMITIVE_BLEND primitiveBlend) = 0;
    virtual QUARTZ_PRIMITIVE_BLEND STDMETHODCALLTYPE GetPrimitiveBlend() const = 0;
    virtual void STDMETHODCALLTYPE SetUnitMode(QUARTZ_UNIT_MODE unitMode) = 0;
    virtual QUARTZ_UNIT_MODE STDMETHODCALLTYPE GetUnitMode() const = 0;
    virtual void STDMETHODCALLTYPE DrawImage(QuartzImage *image, const QUARTZ_POINT_2F *targetOffset = nullptr,
                                             const QUARTZ_RECT_F *imageRectangle = nullptr,
                                             QUARTZ_INTERPOLATION_MODE interpolationMode = QUARTZ_INTERPOLATION_MODE_LINEAR,
                                             QUARTZ_COMPOSITE_MODE compositeMode = QUARTZ_COMPOSITE_MODE_SOURCE_OVER) = 0;
    virtual void STDMETHODCALLTYPE DrawBitmap(QuartzBitmap *bitmap, const QUARTZ_RECT_F *destinationRectangle,
                                              FLOAT opacity, QUARTZ_INTERPOLATION_MODE interpolationMode,
                                              const QUARTZ_RECT_F *sourceRectangle = nullptr,
                                              const QUARTZ_MATRIX_4X4_F *perspectiveTransform = nullptr) = 0;
    using QuartzRenderTarget::DrawBitmap;
    virtual void STDMETHODCALLTYPE PushLayer(const QUARTZ_LAYER_PARAMETERS1 *layerParameters, QuartzLayer *layer) = 0;
    using QuartzRenderTarget::PushLayer;

    HRESULT CreateBitmap(QUARTZ_SIZE_U size, const void *sourceData, UINT32 pitch,
                         const QUARTZ_BITMAP_PROPERTIES1 &bitmapProperties, QuartzBitmap1 **bitmap)
    {
        return CreateBitmap(size, sourceData, pitch, &bitmapProperties, bitmap);
    }
    HRESULT CreateBitmapFromImageIOBitmap(ImageIOBitmapSource *wicBitmapSource,
                                      const QUARTZ_BITMAP_PROPERTIES1 &bitmapProperties, QuartzBitmap1 **bitmap)
    {
        return CreateBitmapFromImageIOBitmap(wicBitmapSource, &bitmapProperties, bitmap);
    }
    HRESULT CreateBitmapFromImageIOBitmap(ImageIOBitmapSource *wicBitmapSource, QuartzBitmap1 **bitmap)
    {
        return CreateBitmapFromImageIOBitmap(wicBitmapSource, static_cast<const QUARTZ_BITMAP_PROPERTIES1 *>(nullptr),
                                         bitmap);
    }
    HRESULT CreateImageBrush(QuartzImage *image, const QUARTZ_IMAGE_BRUSH_PROPERTIES &imageBrushProperties,
                             const QUARTZ_BRUSH_PROPERTIES &brushProperties, QuartzImageBrush **imageBrush)
    {
        return CreateImageBrush(image, &imageBrushProperties, &brushProperties, imageBrush);
    }
    HRESULT CreateImageBrush(QuartzImage *image, const QUARTZ_IMAGE_BRUSH_PROPERTIES &imageBrushProperties,
                             QuartzImageBrush **imageBrush)
    {
        return CreateImageBrush(image, &imageBrushProperties, nullptr, imageBrush);
    }
    void DrawImage(QuartzEffect *effect, QUARTZ_POINT_2F targetOffset,
                   QUARTZ_INTERPOLATION_MODE interpolationMode = QUARTZ_INTERPOLATION_MODE_LINEAR,
                   QUARTZ_COMPOSITE_MODE compositeMode = QUARTZ_COMPOSITE_MODE_SOURCE_OVER);
    void DrawImage(QuartzEffect *effect, QUARTZ_INTERPOLATION_MODE interpolationMode = QUARTZ_INTERPOLATION_MODE_LINEAR,
                   QUARTZ_COMPOSITE_MODE compositeMode = QUARTZ_COMPOSITE_MODE_SOURCE_OVER);
    void DrawImage(QuartzImage *image, QUARTZ_POINT_2F targetOffset,
                   QUARTZ_INTERPOLATION_MODE interpolationMode = QUARTZ_INTERPOLATION_MODE_LINEAR,
                   QUARTZ_COMPOSITE_MODE compositeMode = QUARTZ_COMPOSITE_MODE_SOURCE_OVER)
    {
        DrawImage(image, &targetOffset, nullptr, interpolationMode, compositeMode);
    }
    void DrawBitmap(QuartzBitmap *bitmap, const QUARTZ_RECT_F &destinationRectangle, FLOAT opacity,
                    QUARTZ_INTERPOLATION_MODE interpolationMode, const QUARTZ_RECT_F *sourceRectangle = nullptr)
    {
        DrawBitmap(bitmap, &destinationRectangle, opacity, interpolationMode, sourceRectangle, nullptr);
    }
    void PushLayer(const QUARTZ_LAYER_PARAMETERS1 &layerParameters, QuartzLayer *layer)
    {
        PushLayer(&layerParameters, layer);
    }
};

inline void QuartzDeviceContext::DrawImage(QuartzEffect *effect, QUARTZ_POINT_2F targetOffset,
                                          QUARTZ_INTERPOLATION_MODE interpolationMode,
                                          QUARTZ_COMPOSITE_MODE compositeMode)
{
    QuartzImage *output = nullptr;
    effect->GetOutput(&output);
    DrawImage(output, &targetOffset, nullptr, interpolationMode, compositeMode);
    if (output)
    {
        output->Release();
    }
}
inline void QuartzDeviceContext::DrawImage(QuartzEffect *effect, QUARTZ_INTERPOLATION_MODE interpolationMode,
                                          QUARTZ_COMPOSITE_MODE compositeMode)
{
    QuartzImage *output = nullptr;
    effect->GetOutput(&output);
    DrawImage(output, nullptr, nullptr, interpolationMode, compositeMode);
    if (output)
    {
        output->Release();
    }
}

struct QuartzDeviceContext1 : public QuartzDeviceContext
{
    using MsimeParent = QuartzDeviceContext;
};
struct QuartzDeviceContext2 : public QuartzDeviceContext1
{
    using MsimeParent = QuartzDeviceContext1;
};
struct QuartzDeviceContext3 : public QuartzDeviceContext2
{
    using MsimeParent = QuartzDeviceContext2;
};
struct QuartzDeviceContext4 : public QuartzDeviceContext3
{
    using MsimeParent = QuartzDeviceContext3;
};

struct QuartzSvgAttribute : public QuartzResource
{
    using MsimeParent = QuartzResource;
};

struct QuartzSvgDocument;

struct QuartzSvgElement : public QuartzResource
{
    using MsimeParent = QuartzResource;
    virtual void STDMETHODCALLTYPE GetDocument(QuartzSvgDocument **document) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTagName(WCHAR *name, UINT32 nameCount) = 0;
    virtual UINT32 STDMETHODCALLTYPE GetTagNameLength() = 0;
    virtual BOOL STDMETHODCALLTYPE IsTextContent() = 0;
    virtual void STDMETHODCALLTYPE GetParent(QuartzSvgElement **parent) = 0;
    virtual BOOL STDMETHODCALLTYPE HasChildren() = 0;
    virtual void STDMETHODCALLTYPE GetFirstChild(QuartzSvgElement **child) = 0;
    virtual void STDMETHODCALLTYPE GetLastChild(QuartzSvgElement **child) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPreviousChild(QuartzSvgElement *referenceChild,
                                                       QuartzSvgElement **previousChild) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNextChild(QuartzSvgElement *referenceChild, QuartzSvgElement **nextChild) = 0;
    virtual BOOL STDMETHODCALLTYPE IsAttributeSpecified(const WCHAR *name, BOOL *inherited = nullptr) = 0;
    virtual UINT32 STDMETHODCALLTYPE GetSpecifiedAttributeCount() = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveAttribute(const WCHAR *name) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE type,
                                                        const void *value, UINT32 valueSizeInBytes) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_STRING_TYPE type,
                                                        const WCHAR *value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE type,
                                                        void *value, UINT32 valueSizeInBytes) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_STRING_TYPE type,
                                                        WCHAR *value, UINT32 valueCount) = 0;

    HRESULT SetAttributeValue(const WCHAR *name, FLOAT value)
    {
        return SetAttributeValue(name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE_FLOAT, &value, sizeof(value));
    }
    HRESULT SetAttributeValue(const WCHAR *name, const QUARTZ_SVG_LENGTH &value)
    {
        return SetAttributeValue(name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &value, sizeof(value));
    }
    HRESULT SetAttributeValue(const WCHAR *name, const QUARTZ_SVG_VIEWBOX &value)
    {
        return SetAttributeValue(name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &value, sizeof(value));
    }
    HRESULT GetAttributeValue(const WCHAR *name, FLOAT *value)
    {
        return GetAttributeValue(name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE_FLOAT, value, sizeof(*value));
    }
    HRESULT GetAttributeValue(const WCHAR *name, QUARTZ_SVG_LENGTH *value)
    {
        return GetAttributeValue(name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LENGTH, value, sizeof(*value));
    }
    HRESULT GetAttributeValue(const WCHAR *name, QUARTZ_SVG_VIEWBOX *value)
    {
        return GetAttributeValue(name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, value, sizeof(*value));
    }
};

struct QuartzSvgDocument : public QuartzResource
{
    using MsimeParent = QuartzResource;
    virtual HRESULT STDMETHODCALLTYPE SetViewportSize(QUARTZ_SIZE_F viewportSize) = 0;
    virtual QUARTZ_SIZE_F STDMETHODCALLTYPE GetViewportSize() const = 0;
    virtual HRESULT STDMETHODCALLTYPE SetRoot(QuartzSvgElement *root) = 0;
    virtual void STDMETHODCALLTYPE GetRoot(QuartzSvgElement **root) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindElementById(const WCHAR *id, QuartzSvgElement **svgElement) = 0;
    virtual HRESULT STDMETHODCALLTYPE Serialize(IStream *outputXmlStream, QuartzSvgElement *subtree = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE Deserialize(IStream *inputXmlStream, QuartzSvgElement **subtree) = 0;
};

struct QuartzDeviceContext5 : public QuartzDeviceContext4
{
    using MsimeParent = QuartzDeviceContext4;
    virtual HRESULT STDMETHODCALLTYPE CreateSvgDocument(IStream *inputXmlStream, QUARTZ_SIZE_F viewportSize,
                                                        QuartzSvgDocument **svgDocument) = 0;
    virtual void STDMETHODCALLTYPE DrawSvgDocument(QuartzSvgDocument *svgDocument) = 0;
};

struct QuartzFactory : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE ReloadSystemMetrics() = 0;
    virtual void STDMETHODCALLTYPE GetDesktopDpi(FLOAT *dpiX, FLOAT *dpiY) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateRectangleGeometry(const QUARTZ_RECT_F *rectangle,
                                                              QuartzRectangleGeometry **rectangleGeometry) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateRoundedRectangleGeometry(
        const QUARTZ_ROUNDED_RECT *roundedRectangle, QuartzRoundedRectangleGeometry **roundedRectangleGeometry) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateEllipseGeometry(const QUARTZ_ELLIPSE *ellipse,
                                                            QuartzEllipseGeometry **ellipseGeometry) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreatePathGeometry(QuartzPathGeometry **pathGeometry) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateStrokeStyle(const QUARTZ_STROKE_STYLE_PROPERTIES *strokeStyleProperties,
                                                        const FLOAT *dashes, UINT32 dashesCount,
                                                        QuartzStrokeStyle **strokeStyle) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateDrawingStateBlock(
        const QUARTZ_DRAWING_STATE_DESCRIPTION *drawingStateDescription, CoreTextRenderingParams *textRenderingParams,
        QuartzDrawingStateBlock **drawingStateBlock) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateHwndRenderTarget(
        const QUARTZ_RENDER_TARGET_PROPERTIES *renderTargetProperties,
        const QUARTZ_HWND_RENDER_TARGET_PROPERTIES *hwndRenderTargetProperties,
        QuartzHwndRenderTarget **hwndRenderTarget) = 0;

    HRESULT CreateRectangleGeometry(const QUARTZ_RECT_F &rectangle, QuartzRectangleGeometry **rectangleGeometry)
    {
        return CreateRectangleGeometry(&rectangle, rectangleGeometry);
    }
    HRESULT CreateRoundedRectangleGeometry(const QUARTZ_ROUNDED_RECT &roundedRectangle,
                                           QuartzRoundedRectangleGeometry **roundedRectangleGeometry)
    {
        return CreateRoundedRectangleGeometry(&roundedRectangle, roundedRectangleGeometry);
    }
    HRESULT CreateEllipseGeometry(const QUARTZ_ELLIPSE &ellipse, QuartzEllipseGeometry **ellipseGeometry)
    {
        return CreateEllipseGeometry(&ellipse, ellipseGeometry);
    }
    HRESULT CreateStrokeStyle(const QUARTZ_STROKE_STYLE_PROPERTIES &strokeStyleProperties, const FLOAT *dashes,
                              UINT32 dashesCount, QuartzStrokeStyle **strokeStyle)
    {
        return CreateStrokeStyle(&strokeStyleProperties, dashes, dashesCount, strokeStyle);
    }
    HRESULT CreateHwndRenderTarget(const QUARTZ_RENDER_TARGET_PROPERTIES &renderTargetProperties,
                                   const QUARTZ_HWND_RENDER_TARGET_PROPERTIES &hwndRenderTargetProperties,
                                   QuartzHwndRenderTarget **hwndRenderTarget)
    {
        return CreateHwndRenderTarget(&renderTargetProperties, &hwndRenderTargetProperties, hwndRenderTarget);
    }
};

struct QuartzFactory1 : public QuartzFactory
{
    using MsimeParent = QuartzFactory;
};

HRESULT QuartzCreateFactory(QUARTZ_FACTORY_TYPE factoryType, REFIID riid, const QUARTZ_FACTORY_OPTIONS *factoryOptions,
                          void **factory);
template <class Factory>
HRESULT QuartzCreateFactory(QUARTZ_FACTORY_TYPE factoryType, Factory **factory)
{
    return QuartzCreateFactory(factoryType, __uuidof(Factory), nullptr, reinterpret_cast<void **>(factory));
}
template <class Factory>
HRESULT QuartzCreateFactory(QUARTZ_FACTORY_TYPE factoryType, const QUARTZ_FACTORY_OPTIONS &factoryOptions,
                          Factory **factory)
{
    return QuartzCreateFactory(factoryType, __uuidof(Factory), &factoryOptions, reinterpret_cast<void **>(factory));
}

// 效果的 CLSID（只实现了高斯模糊）
inline constexpr CLSID CLSID_QuartzGaussianBlur = {0x1feb6d69, 0x2fe6, 0x4ac9, {0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5}};
inline constexpr CLSID CLSID_QuartzFlood = {0x61c23c20, 0xae69, 0x4d8e, {0x94, 0xcf, 0x50, 0x07, 0x8d, 0xf6, 0x38, 0xf2}};
inline constexpr CLSID CLSID_QuartzBlend = {0x81c5b77b, 0x13f8, 0x4cdd, {0xad, 0x20, 0xc8, 0x90, 0x54, 0x7a, 0xc6, 0x5d}};

// ---------------------------------------------------------------------------------------------
// Quartz:: 名字空间：结构的构造函数与 Matrix3x2F / ColorF
// ---------------------------------------------------------------------------------------------
namespace Quartz
{
inline QUARTZ_POINT_2F Point2F(FLOAT x = 0.0f, FLOAT y = 0.0f)
{
    return {x, y};
}
inline QUARTZ_POINT_2U Point2U(UINT32 x = 0, UINT32 y = 0)
{
    return {x, y};
}
inline QUARTZ_SIZE_F SizeF(FLOAT width = 0.0f, FLOAT height = 0.0f)
{
    return {width, height};
}
inline QUARTZ_SIZE_U SizeU(UINT32 width = 0, UINT32 height = 0)
{
    return {width, height};
}
inline QUARTZ_RECT_F RectF(FLOAT left = 0.0f, FLOAT top = 0.0f, FLOAT right = 0.0f, FLOAT bottom = 0.0f)
{
    return {left, top, right, bottom};
}
inline QUARTZ_RECT_U RectU(UINT32 left = 0, UINT32 top = 0, UINT32 right = 0, UINT32 bottom = 0)
{
    return {left, top, right, bottom};
}
inline QUARTZ_RECT_F InfiniteRect()
{
    return {-FLT_MAX, -FLT_MAX, FLT_MAX, FLT_MAX};
}
inline QUARTZ_ROUNDED_RECT RoundedRect(const QUARTZ_RECT_F &rect, FLOAT radiusX, FLOAT radiusY)
{
    return {rect, radiusX, radiusY};
}
inline QUARTZ_ELLIPSE Ellipse(const QUARTZ_POINT_2F &center, FLOAT radiusX, FLOAT radiusY)
{
    return {center, radiusX, radiusY};
}
inline QUARTZ_BEZIER_SEGMENT BezierSegment(const QUARTZ_POINT_2F &point1, const QUARTZ_POINT_2F &point2,
                                         const QUARTZ_POINT_2F &point3)
{
    return {point1, point2, point3};
}
inline QUARTZ_QUADRATIC_BEZIER_SEGMENT QuadraticBezierSegment(const QUARTZ_POINT_2F &point1, const QUARTZ_POINT_2F &point2)
{
    return {point1, point2};
}
inline QUARTZ_ARC_SEGMENT ArcSegment(const QUARTZ_POINT_2F &point, const QUARTZ_SIZE_F &size, FLOAT rotationAngle,
                                   QUARTZ_SWEEP_DIRECTION sweepDirection, QUARTZ_ARC_SIZE arcSize)
{
    return {point, size, rotationAngle, sweepDirection, arcSize};
}
inline QUARTZ_PIXEL_FORMAT PixelFormat(QUARTZ_FORMAT format = QUARTZ_FORMAT_UNKNOWN,
                                     QUARTZ_ALPHA_MODE alphaMode = QUARTZ_ALPHA_MODE_UNKNOWN)
{
    return {format, alphaMode};
}
inline QUARTZ_BITMAP_PROPERTIES BitmapProperties(const QUARTZ_PIXEL_FORMAT &pixelFormat = PixelFormat(), FLOAT dpiX = 96.0f,
                                               FLOAT dpiY = 96.0f)
{
    return {pixelFormat, dpiX, dpiY};
}
inline QUARTZ_BITMAP_PROPERTIES1 BitmapProperties1(QUARTZ_BITMAP_OPTIONS bitmapOptions = QUARTZ_BITMAP_OPTIONS_NONE,
                                                 const QUARTZ_PIXEL_FORMAT &pixelFormat = PixelFormat(),
                                                 FLOAT dpiX = 96.0f, FLOAT dpiY = 96.0f,
                                                 QuartzColorContext *colorContext = nullptr)
{
    return {pixelFormat, dpiX, dpiY, bitmapOptions, colorContext};
}
inline QUARTZ_RENDER_TARGET_PROPERTIES RenderTargetProperties(
    QUARTZ_RENDER_TARGET_TYPE type = QUARTZ_RENDER_TARGET_TYPE_DEFAULT,
    const QUARTZ_PIXEL_FORMAT &pixelFormat = PixelFormat(), FLOAT dpiX = 0.0f, FLOAT dpiY = 0.0f,
    QUARTZ_RENDER_TARGET_USAGE usage = QUARTZ_RENDER_TARGET_USAGE_NONE,
    QUARTZ_FEATURE_LEVEL minLevel = QUARTZ_FEATURE_LEVEL_DEFAULT)
{
    return {type, pixelFormat, dpiX, dpiY, usage, minLevel};
}
inline QUARTZ_HWND_RENDER_TARGET_PROPERTIES HwndRenderTargetProperties(
    HWND hwnd, QUARTZ_SIZE_U pixelSize = SizeU(0, 0), QUARTZ_PRESENT_OPTIONS presentOptions = QUARTZ_PRESENT_OPTIONS_NONE)
{
    return {hwnd, pixelSize, presentOptions};
}
inline QUARTZ_STROKE_STYLE_PROPERTIES StrokeStyleProperties(QUARTZ_CAP_STYLE startCap = QUARTZ_CAP_STYLE_FLAT,
                                                          QUARTZ_CAP_STYLE endCap = QUARTZ_CAP_STYLE_FLAT,
                                                          QUARTZ_CAP_STYLE dashCap = QUARTZ_CAP_STYLE_FLAT,
                                                          QUARTZ_LINE_JOIN lineJoin = QUARTZ_LINE_JOIN_MITER,
                                                          FLOAT miterLimit = 10.0f,
                                                          QUARTZ_DASH_STYLE dashStyle = QUARTZ_DASH_STYLE_SOLID,
                                                          FLOAT dashOffset = 0.0f)
{
    return {startCap, endCap, dashCap, lineJoin, miterLimit, dashStyle, dashOffset};
}
inline QUARTZ_BITMAP_BRUSH_PROPERTIES BitmapBrushProperties(
    QUARTZ_EXTEND_MODE extendModeX = QUARTZ_EXTEND_MODE_CLAMP, QUARTZ_EXTEND_MODE extendModeY = QUARTZ_EXTEND_MODE_CLAMP,
    QUARTZ_BITMAP_INTERPOLATION_MODE interpolationMode = QUARTZ_BITMAP_INTERPOLATION_MODE_LINEAR)
{
    return {extendModeX, extendModeY, interpolationMode};
}
inline QUARTZ_IMAGE_BRUSH_PROPERTIES ImageBrushProperties(
    QUARTZ_RECT_F sourceRectangle, QUARTZ_EXTEND_MODE extendModeX = QUARTZ_EXTEND_MODE_CLAMP,
    QUARTZ_EXTEND_MODE extendModeY = QUARTZ_EXTEND_MODE_CLAMP,
    QUARTZ_INTERPOLATION_MODE interpolationMode = QUARTZ_INTERPOLATION_MODE_LINEAR)
{
    return {sourceRectangle, extendModeX, extendModeY, interpolationMode};
}

class Matrix3x2F : public QUARTZ_MATRIX_3X2_F
{
  public:
    Matrix3x2F(FLOAT m11, FLOAT m12, FLOAT m21, FLOAT m22, FLOAT m31, FLOAT m32)
    {
        _11 = m11;
        _12 = m12;
        _21 = m21;
        _22 = m22;
        _31 = m31;
        _32 = m32;
    }
    Matrix3x2F()
    {
        _11 = 1.0f;
        _12 = 0.0f;
        _21 = 0.0f;
        _22 = 1.0f;
        _31 = 0.0f;
        _32 = 0.0f;
    }
    Matrix3x2F(const QUARTZ_MATRIX_3X2_F &other)
    {
        _11 = other._11;
        _12 = other._12;
        _21 = other._21;
        _22 = other._22;
        _31 = other._31;
        _32 = other._32;
    }

    static Matrix3x2F Identity()
    {
        return Matrix3x2F(1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    }
    static Matrix3x2F Translation(QUARTZ_SIZE_F size)
    {
        return Matrix3x2F(1.0f, 0.0f, 0.0f, 1.0f, size.width, size.height);
    }
    static Matrix3x2F Translation(FLOAT x, FLOAT y)
    {
        return Translation(SizeF(x, y));
    }
    static Matrix3x2F Scale(QUARTZ_SIZE_F size, QUARTZ_POINT_2F center = Point2F())
    {
        return Matrix3x2F(size.width, 0.0f, 0.0f, size.height, center.x - size.width * center.x,
                          center.y - size.height * center.y);
    }
    static Matrix3x2F Scale(FLOAT x, FLOAT y, QUARTZ_POINT_2F center = Point2F())
    {
        return Scale(SizeF(x, y), center);
    }
    static Matrix3x2F Rotation(FLOAT angle, QUARTZ_POINT_2F center = Point2F())
    {
        const double radians = static_cast<double>(angle) * 3.14159265358979323846 / 180.0;
        const FLOAT c = static_cast<FLOAT>(std::cos(radians));
        const FLOAT s = static_cast<FLOAT>(std::sin(radians));
        return Matrix3x2F(c, s, -s, c, center.x - center.x * c + center.y * s,
                          center.y - center.x * s - center.y * c);
    }
    static Matrix3x2F Skew(FLOAT angleX, FLOAT angleY, QUARTZ_POINT_2F center = Point2F())
    {
        const FLOAT tx = static_cast<FLOAT>(std::tan(static_cast<double>(angleX) * 3.14159265358979323846 / 180.0));
        const FLOAT ty = static_cast<FLOAT>(std::tan(static_cast<double>(angleY) * 3.14159265358979323846 / 180.0));
        return Matrix3x2F(1.0f, ty, tx, 1.0f, -center.y * tx, -center.x * ty);
    }
    static const Matrix3x2F *ReinterpretBaseType(const QUARTZ_MATRIX_3X2_F *matrix)
    {
        return static_cast<const Matrix3x2F *>(matrix);
    }
    static Matrix3x2F *ReinterpretBaseType(QUARTZ_MATRIX_3X2_F *matrix)
    {
        return static_cast<Matrix3x2F *>(matrix);
    }

    FLOAT Determinant() const
    {
        return _11 * _22 - _12 * _21;
    }
    bool IsInvertible() const
    {
        return Determinant() != 0.0f;
    }
    bool Invert()
    {
        const FLOAT det = Determinant();
        if (det == 0.0f)
        {
            return false;
        }
        const FLOAT inv = 1.0f / det;
        const Matrix3x2F m = *this;
        _11 = m._22 * inv;
        _12 = -m._12 * inv;
        _21 = -m._21 * inv;
        _22 = m._11 * inv;
        _31 = (m._21 * m._32 - m._22 * m._31) * inv;
        _32 = (m._12 * m._31 - m._11 * m._32) * inv;
        return true;
    }
    bool IsIdentity() const
    {
        return _11 == 1.0f && _12 == 0.0f && _21 == 0.0f && _22 == 1.0f && _31 == 0.0f && _32 == 0.0f;
    }
    void SetProduct(const Matrix3x2F &a, const Matrix3x2F &b)
    {
        const FLOAT m11 = a._11 * b._11 + a._12 * b._21;
        const FLOAT m12 = a._11 * b._12 + a._12 * b._22;
        const FLOAT m21 = a._21 * b._11 + a._22 * b._21;
        const FLOAT m22 = a._21 * b._12 + a._22 * b._22;
        const FLOAT m31 = a._31 * b._11 + a._32 * b._21 + b._31;
        const FLOAT m32 = a._31 * b._12 + a._32 * b._22 + b._32;
        _11 = m11;
        _12 = m12;
        _21 = m21;
        _22 = m22;
        _31 = m31;
        _32 = m32;
    }
    Matrix3x2F operator*(const QUARTZ_MATRIX_3X2_F &other) const
    {
        Matrix3x2F result;
        result.SetProduct(*this, Matrix3x2F(other));
        return result;
    }
    QUARTZ_POINT_2F TransformPoint(QUARTZ_POINT_2F point) const
    {
        return {point.x * _11 + point.y * _21 + _31, point.x * _12 + point.y * _22 + _32};
    }
};

inline QUARTZ_MATRIX_3X2_F IdentityMatrix()
{
    return Matrix3x2F::Identity();
}
inline Matrix3x2F operator*(const QUARTZ_MATRIX_3X2_F &a, const QUARTZ_MATRIX_3X2_F &b)
{
    Matrix3x2F result;
    result.SetProduct(Matrix3x2F(a), Matrix3x2F(b));
    return result;
}

inline QUARTZ_BRUSH_PROPERTIES BrushProperties(FLOAT opacity = 1.0f,
                                             const QUARTZ_MATRIX_3X2_F &transform = IdentityMatrix())
{
    return {opacity, transform};
}
inline QUARTZ_LAYER_PARAMETERS LayerParameters(const QUARTZ_RECT_F &contentBounds = InfiniteRect(),
                                             QuartzGeometry *geometricMask = nullptr,
                                             QUARTZ_ANTIALIAS_MODE maskAntialiasMode = QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             QUARTZ_MATRIX_3X2_F maskTransform = IdentityMatrix(), FLOAT opacity = 1.0f,
                                             QuartzBrush *opacityBrush = nullptr,
                                             QUARTZ_LAYER_OPTIONS layerOptions = QUARTZ_LAYER_OPTIONS_NONE)
{
    return {contentBounds, geometricMask, maskAntialiasMode, maskTransform, opacity, opacityBrush, layerOptions};
}
inline QUARTZ_LAYER_PARAMETERS1 LayerParameters1(const QUARTZ_RECT_F &contentBounds = InfiniteRect(),
                                               QuartzGeometry *geometricMask = nullptr,
                                               QUARTZ_ANTIALIAS_MODE maskAntialiasMode = QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE,
                                               QUARTZ_MATRIX_3X2_F maskTransform = IdentityMatrix(),
                                               FLOAT opacity = 1.0f, QuartzBrush *opacityBrush = nullptr,
                                               QUARTZ_LAYER_OPTIONS1 layerOptions = QUARTZ_LAYER_OPTIONS1_NONE)
{
    return {contentBounds, geometricMask, maskAntialiasMode, maskTransform, opacity, opacityBrush, layerOptions};
}

class ColorF : public QUARTZ_COLOR_F
{
  public:
    enum Enum
    {
        AliceBlue = 0xF0F8FF,
        AntiqueWhite = 0xFAEBD7,
        Aqua = 0x00FFFF,
        Aquamarine = 0x7FFFD4,
        Azure = 0xF0FFFF,
        Beige = 0xF5F5DC,
        Bisque = 0xFFE4C4,
        Black = 0x000000,
        BlanchedAlmond = 0xFFEBCD,
        Blue = 0x0000FF,
        BlueViolet = 0x8A2BE2,
        Brown = 0xA52A2A,
        BurlyWood = 0xDEB887,
        CadetBlue = 0x5F9EA0,
        Chartreuse = 0x7FFF00,
        Chocolate = 0xD2691E,
        Coral = 0xFF7F50,
        CornflowerBlue = 0x6495ED,
        Cornsilk = 0xFFF8DC,
        Crimson = 0xDC143C,
        Cyan = 0x00FFFF,
        DarkBlue = 0x00008B,
        DarkCyan = 0x008B8B,
        DarkGoldenrod = 0xB8860B,
        DarkGray = 0xA9A9A9,
        DarkGreen = 0x006400,
        DarkKhaki = 0xBDB76B,
        DarkMagenta = 0x8B008B,
        DarkOliveGreen = 0x556B2F,
        DarkOrange = 0xFF8C00,
        DarkOrchid = 0x9932CC,
        DarkRed = 0x8B0000,
        DarkSalmon = 0xE9967A,
        DarkSeaGreen = 0x8FBC8F,
        DarkSlateBlue = 0x483D8B,
        DarkSlateGray = 0x2F4F4F,
        DarkTurquoise = 0x00CED1,
        DarkViolet = 0x9400D3,
        DeepPink = 0xFF1493,
        DeepSkyBlue = 0x00BFFF,
        DimGray = 0x696969,
        DodgerBlue = 0x1E90FF,
        Firebrick = 0xB22222,
        FloralWhite = 0xFFFAF0,
        ForestGreen = 0x228B22,
        Fuchsia = 0xFF00FF,
        Gainsboro = 0xDCDCDC,
        GhostWhite = 0xF8F8FF,
        Gold = 0xFFD700,
        Goldenrod = 0xDAA520,
        Gray = 0x808080,
        Green = 0x008000,
        GreenYellow = 0xADFF2F,
        Honeydew = 0xF0FFF0,
        HotPink = 0xFF69B4,
        IndianRed = 0xCD5C5C,
        Indigo = 0x4B0082,
        Ivory = 0xFFFFF0,
        Khaki = 0xF0E68C,
        Lavender = 0xE6E6FA,
        LavenderBlush = 0xFFF0F5,
        LawnGreen = 0x7CFC00,
        LemonChiffon = 0xFFFACD,
        LightBlue = 0xADD8E6,
        LightCoral = 0xF08080,
        LightCyan = 0xE0FFFF,
        LightGoldenrodYellow = 0xFAFAD2,
        LightGreen = 0x90EE90,
        LightGray = 0xD3D3D3,
        LightPink = 0xFFB6C1,
        LightSalmon = 0xFFA07A,
        LightSeaGreen = 0x20B2AA,
        LightSkyBlue = 0x87CEFA,
        LightSlateGray = 0x778899,
        LightSteelBlue = 0xB0C4DE,
        LightYellow = 0xFFFFE0,
        Lime = 0x00FF00,
        LimeGreen = 0x32CD32,
        Linen = 0xFAF0E6,
        Magenta = 0xFF00FF,
        Maroon = 0x800000,
        MediumAquamarine = 0x66CDAA,
        MediumBlue = 0x0000CD,
        MediumOrchid = 0xBA55D3,
        MediumPurple = 0x9370DB,
        MediumSeaGreen = 0x3CB371,
        MediumSlateBlue = 0x7B68EE,
        MediumSpringGreen = 0x00FA9A,
        MediumTurquoise = 0x48D1CC,
        MediumVioletRed = 0xC71585,
        MidnightBlue = 0x191970,
        MintCream = 0xF5FFFA,
        MistyRose = 0xFFE4E1,
        Moccasin = 0xFFE4B5,
        NavajoWhite = 0xFFDEAD,
        Navy = 0x000080,
        OldLace = 0xFDF5E6,
        Olive = 0x808000,
        OliveDrab = 0x6B8E23,
        Orange = 0xFFA500,
        OrangeRed = 0xFF4500,
        Orchid = 0xDA70D6,
        PaleGoldenrod = 0xEEE8AA,
        PaleGreen = 0x98FB98,
        PaleTurquoise = 0xAFEEEE,
        PaleVioletRed = 0xDB7093,
        PapayaWhip = 0xFFEFD5,
        PeachPuff = 0xFFDAB9,
        Peru = 0xCD853F,
        Pink = 0xFFC0CB,
        Plum = 0xDDA0DD,
        PowderBlue = 0xB0E0E6,
        Purple = 0x800080,
        Red = 0xFF0000,
        RosyBrown = 0xBC8F8F,
        RoyalBlue = 0x4169E1,
        SaddleBrown = 0x8B4513,
        Salmon = 0xFA8072,
        SandyBrown = 0xF4A460,
        SeaGreen = 0x2E8B57,
        SeaShell = 0xFFF5EE,
        Sienna = 0xA0522D,
        Silver = 0xC0C0C0,
        SkyBlue = 0x87CEEB,
        SlateBlue = 0x6A5ACD,
        SlateGray = 0x708090,
        Snow = 0xFFFAFA,
        SpringGreen = 0x00FF7F,
        SteelBlue = 0x4682B4,
        Tan = 0xD2B48C,
        Teal = 0x008080,
        Thistle = 0xD8BFD8,
        Tomato = 0xFF6347,
        Turquoise = 0x40E0D0,
        Violet = 0xEE82EE,
        Wheat = 0xF5DEB3,
        White = 0xFFFFFF,
        WhiteSmoke = 0xF5F5F5,
        Yellow = 0xFFFF00,
        YellowGreen = 0x9ACD32,
    };

    ColorF(UINT32 rgb, FLOAT alpha = 1.0f)
    {
        Init(rgb, alpha);
    }
    ColorF(Enum knownColor, FLOAT alpha = 1.0f)
    {
        Init(static_cast<UINT32>(knownColor), alpha);
    }
    ColorF(FLOAT red, FLOAT green, FLOAT blue, FLOAT alpha = 1.0f)
    {
        r = red;
        g = green;
        b = blue;
        a = alpha;
    }
    ColorF(int rgb, FLOAT alpha = 1.0f)
    {
        Init(static_cast<UINT32>(rgb), alpha);
    }
    ColorF(long rgb, FLOAT alpha = 1.0f)
    {
        Init(static_cast<UINT32>(rgb), alpha);
    }
    ColorF(unsigned long rgb, FLOAT alpha = 1.0f)
    {
        Init(static_cast<UINT32>(rgb), alpha);
    }

  private:
    void Init(UINT32 rgb, FLOAT alpha)
    {
        constexpr UINT32 redShift = 16;
        constexpr UINT32 greenShift = 8;
        constexpr UINT32 blueShift = 0;
        r = static_cast<FLOAT>((rgb >> redShift) & 0xff) / 255.0f;
        g = static_cast<FLOAT>((rgb >> greenShift) & 0xff) / 255.0f;
        b = static_cast<FLOAT>((rgb >> blueShift) & 0xff) / 255.0f;
        a = alpha;
    }
};
} // namespace Quartz

inline bool operator==(const QUARTZ_SIZE_F &a, const QUARTZ_SIZE_F &b)
{
    return a.width == b.width && a.height == b.height;
}
inline bool operator!=(const QUARTZ_SIZE_F &a, const QUARTZ_SIZE_F &b)
{
    return !(a == b);
}
inline bool operator==(const QUARTZ_SIZE_U &a, const QUARTZ_SIZE_U &b)
{
    return a.width == b.width && a.height == b.height;
}
inline bool operator!=(const QUARTZ_SIZE_U &a, const QUARTZ_SIZE_U &b)
{
    return !(a == b);
}
