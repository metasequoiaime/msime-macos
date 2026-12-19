#pragma once

// CoreText 文字排版接口，实现在 ui/src/apple/coretext_*.cpp。接口形状、方法名与参考实现（msime-windows）所用的
// 文字排版接口一致，只声明参考实现及其各界面模块用到的部分。文本位置、长度都按 wchar_t 计（macOS 上是码点，
// 见 docs/PORTING.md）。名字映射见同目录的 README.md。
//
// 排版语义与参考实现一致：布局框左上为原点；行高默认取该行字体的 ascent + descent + lineGap，基线在 ascent 处；
// UNIFORM 行距下每行高 lineSpacing、基线 baseline。字体族名按参考实现里的 Windows 字体名传入，映射到 macOS 上的
// 等价字体（Microsoft YaHei / Noto Sans SC → PingFang SC，Segoe UI → 系统字体，Consolas → Menlo，
// Segoe UI Emoji → Apple Color Emoji；本机装了同名字体时直接用它）；"Segoe Fluent Icons" / "Segoe MDL2 Assets"
// 是内置的虚拟图标字体，常用图标码位用 SF Symbols 画出，其余码位报告为缺字。
#include "AppleRef.h"

using INT16 = std::int16_t;

enum CORETEXT_FACTORY_TYPE : UINT32
{
    CORETEXT_FACTORY_TYPE_SHARED = 0,
    CORETEXT_FACTORY_TYPE_ISOLATED = 1,
};
struct CORETEXT_FONT_AXIS_VALUE
{
    UINT32 axisTag;
    FLOAT value;
};
constexpr UINT32 CORETEXT_FONT_AXIS_TAG_WEIGHT = 0x74676877u; // 'wght'

enum CORETEXT_FONT_WEIGHT : UINT32
{
    CORETEXT_FONT_WEIGHT_THIN = 100,
    CORETEXT_FONT_WEIGHT_EXTRA_LIGHT = 200,
    CORETEXT_FONT_WEIGHT_ULTRA_LIGHT = 200,
    CORETEXT_FONT_WEIGHT_LIGHT = 300,
    CORETEXT_FONT_WEIGHT_SEMI_LIGHT = 350,
    CORETEXT_FONT_WEIGHT_NORMAL = 400,
    CORETEXT_FONT_WEIGHT_REGULAR = 400,
    CORETEXT_FONT_WEIGHT_MEDIUM = 500,
    CORETEXT_FONT_WEIGHT_DEMI_BOLD = 600,
    CORETEXT_FONT_WEIGHT_SEMI_BOLD = 600,
    CORETEXT_FONT_WEIGHT_BOLD = 700,
    CORETEXT_FONT_WEIGHT_EXTRA_BOLD = 800,
    CORETEXT_FONT_WEIGHT_ULTRA_BOLD = 800,
    CORETEXT_FONT_WEIGHT_BLACK = 900,
    CORETEXT_FONT_WEIGHT_HEAVY = 900,
    CORETEXT_FONT_WEIGHT_EXTRA_BLACK = 950,
    CORETEXT_FONT_WEIGHT_ULTRA_BLACK = 950,
};
enum CORETEXT_FONT_STYLE : UINT32
{
    CORETEXT_FONT_STYLE_NORMAL = 0,
    CORETEXT_FONT_STYLE_OBLIQUE = 1,
    CORETEXT_FONT_STYLE_ITALIC = 2,
};
enum CORETEXT_FONT_STRETCH : UINT32
{
    CORETEXT_FONT_STRETCH_UNDEFINED = 0,
    CORETEXT_FONT_STRETCH_ULTRA_CONDENSED = 1,
    CORETEXT_FONT_STRETCH_EXTRA_CONDENSED = 2,
    CORETEXT_FONT_STRETCH_CONDENSED = 3,
    CORETEXT_FONT_STRETCH_SEMI_CONDENSED = 4,
    CORETEXT_FONT_STRETCH_NORMAL = 5,
    CORETEXT_FONT_STRETCH_MEDIUM = 5,
    CORETEXT_FONT_STRETCH_SEMI_EXPANDED = 6,
    CORETEXT_FONT_STRETCH_EXPANDED = 7,
    CORETEXT_FONT_STRETCH_EXTRA_EXPANDED = 8,
    CORETEXT_FONT_STRETCH_ULTRA_EXPANDED = 9,
};
enum CORETEXT_FONT_SIMULATIONS : UINT32
{
    CORETEXT_FONT_SIMULATIONS_NONE = 0,
    CORETEXT_FONT_SIMULATIONS_BOLD = 1,
    CORETEXT_FONT_SIMULATIONS_OBLIQUE = 2,
};
enum CORETEXT_TEXT_ALIGNMENT : UINT32
{
    CORETEXT_TEXT_ALIGNMENT_LEADING = 0,
    CORETEXT_TEXT_ALIGNMENT_TRAILING = 1,
    CORETEXT_TEXT_ALIGNMENT_CENTER = 2,
    CORETEXT_TEXT_ALIGNMENT_JUSTIFIED = 3,
};
enum CORETEXT_PARAGRAPH_ALIGNMENT : UINT32
{
    CORETEXT_PARAGRAPH_ALIGNMENT_NEAR = 0,
    CORETEXT_PARAGRAPH_ALIGNMENT_FAR = 1,
    CORETEXT_PARAGRAPH_ALIGNMENT_CENTER = 2,
};
enum CORETEXT_WORD_WRAPPING : UINT32
{
    CORETEXT_WORD_WRAPPING_WRAP = 0,
    CORETEXT_WORD_WRAPPING_NO_WRAP = 1,
    CORETEXT_WORD_WRAPPING_EMERGENCY_BREAK = 2,
    CORETEXT_WORD_WRAPPING_WHOLE_WORD = 3,
    CORETEXT_WORD_WRAPPING_CHARACTER = 4,
};
enum CORETEXT_READING_DIRECTION : UINT32
{
    CORETEXT_READING_DIRECTION_LEFT_TO_RIGHT = 0,
    CORETEXT_READING_DIRECTION_RIGHT_TO_LEFT = 1,
    CORETEXT_READING_DIRECTION_TOP_TO_BOTTOM = 2,
    CORETEXT_READING_DIRECTION_BOTTOM_TO_TOP = 3,
};
enum CORETEXT_FLOW_DIRECTION : UINT32
{
    CORETEXT_FLOW_DIRECTION_TOP_TO_BOTTOM = 0,
    CORETEXT_FLOW_DIRECTION_BOTTOM_TO_TOP = 1,
    CORETEXT_FLOW_DIRECTION_LEFT_TO_RIGHT = 2,
    CORETEXT_FLOW_DIRECTION_RIGHT_TO_LEFT = 3,
};
enum CORETEXT_TRIMMING_GRANULARITY : UINT32
{
    CORETEXT_TRIMMING_GRANULARITY_NONE = 0,
    CORETEXT_TRIMMING_GRANULARITY_CHARACTER = 1,
    CORETEXT_TRIMMING_GRANULARITY_WORD = 2,
};
enum CORETEXT_LINE_SPACING_METHOD : UINT32
{
    CORETEXT_LINE_SPACING_METHOD_DEFAULT = 0,
    CORETEXT_LINE_SPACING_METHOD_UNIFORM = 1,
    CORETEXT_LINE_SPACING_METHOD_PROPORTIONAL = 2,
};
enum CORETEXT_BREAK_CONDITION : UINT32
{
    CORETEXT_BREAK_CONDITION_NEUTRAL = 0,
    CORETEXT_BREAK_CONDITION_CAN_BREAK = 1,
    CORETEXT_BREAK_CONDITION_MAY_NOT_BREAK = 2,
    CORETEXT_BREAK_CONDITION_MUST_BREAK = 3,
};
enum CORETEXT_MEASURING_MODE : UINT32
{
    CORETEXT_MEASURING_MODE_NATURAL = 0,
    CORETEXT_MEASURING_MODE_GDI_CLASSIC = 1,
    CORETEXT_MEASURING_MODE_GDI_NATURAL = 2,
};
enum CORETEXT_NUMBER_SUBSTITUTION_METHOD : UINT32
{
    CORETEXT_NUMBER_SUBSTITUTION_METHOD_FROM_CULTURE = 0,
    CORETEXT_NUMBER_SUBSTITUTION_METHOD_CONTEXTUAL = 1,
    CORETEXT_NUMBER_SUBSTITUTION_METHOD_NONE = 2,
    CORETEXT_NUMBER_SUBSTITUTION_METHOD_NATIONAL = 3,
    CORETEXT_NUMBER_SUBSTITUTION_METHOD_TRADITIONAL = 4,
};

struct CORETEXT_TEXT_RANGE
{
    UINT32 startPosition;
    UINT32 length;
};
struct CORETEXT_TRIMMING
{
    CORETEXT_TRIMMING_GRANULARITY granularity;
    UINT32 delimiter;
    UINT32 delimiterCount;
};
struct CORETEXT_FONT_METRICS
{
    UINT16 designUnitsPerEm;
    UINT16 ascent;
    UINT16 descent;
    INT16 lineGap;
    UINT16 capHeight;
    UINT16 xHeight;
    INT16 underlinePosition;
    UINT16 underlineThickness;
    INT16 strikethroughPosition;
    UINT16 strikethroughThickness;
};
struct CORETEXT_TEXT_METRICS
{
    FLOAT left;
    FLOAT top;
    FLOAT width;
    FLOAT widthIncludingTrailingWhitespace;
    FLOAT height;
    FLOAT layoutWidth;
    FLOAT layoutHeight;
    UINT32 maxBidiReorderingDepth;
    UINT32 lineCount;
};
struct CORETEXT_LINE_METRICS
{
    UINT32 length;
    UINT32 trailingWhitespaceLength;
    UINT32 newlineLength;
    FLOAT height;
    FLOAT baseline;
    BOOL isTrimmed;
};
struct CORETEXT_CLUSTER_METRICS
{
    FLOAT width;
    UINT16 length;
    UINT16 canWrapLineAfter : 1;
    UINT16 isWhitespace : 1;
    UINT16 isNewline : 1;
    UINT16 isSoftHyphen : 1;
    UINT16 isRightToLeft : 1;
    UINT16 padding : 11;
};
struct CORETEXT_OVERHANG_METRICS
{
    FLOAT left;
    FLOAT top;
    FLOAT right;
    FLOAT bottom;
};
struct CORETEXT_HIT_TEST_METRICS
{
    UINT32 textPosition;
    UINT32 length;
    FLOAT left;
    FLOAT top;
    FLOAT width;
    FLOAT height;
    UINT32 bidiLevel;
    BOOL isText;
    BOOL isTrimmed;
};
struct CORETEXT_INLINE_OBJECT_METRICS
{
    FLOAT width;
    FLOAT height;
    FLOAT baseline;
    BOOL supportsSideways;
};
struct CORETEXT_UNICODE_RANGE
{
    UINT32 first;
    UINT32 last;
};
struct CORETEXT_UNDERLINE
{
    FLOAT width;
    FLOAT thickness;
    FLOAT offset;
    FLOAT runHeight;
    CORETEXT_READING_DIRECTION readingDirection;
    CORETEXT_FLOW_DIRECTION flowDirection;
    const WCHAR *localeName;
    CORETEXT_MEASURING_MODE measuringMode;
};
struct CORETEXT_STRIKETHROUGH
{
    FLOAT width;
    FLOAT thickness;
    FLOAT offset;
    CORETEXT_READING_DIRECTION readingDirection;
    CORETEXT_FLOW_DIRECTION flowDirection;
    const WCHAR *localeName;
    CORETEXT_MEASURING_MODE measuringMode;
};
struct CORETEXT_MATRIX
{
    FLOAT m11;
    FLOAT m12;
    FLOAT m21;
    FLOAT m22;
    FLOAT dx;
    FLOAT dy;
};
struct CORETEXT_GLYPH_RUN;
struct CORETEXT_GLYPH_RUN_DESCRIPTION;

MSIME_COM_IID(CoreTextFactory)
MSIME_COM_IID(CoreTextFactory1)
MSIME_COM_IID(CoreTextFactory2)
MSIME_COM_IID(CoreTextFontCollection)
MSIME_COM_IID(CoreTextFontList)
MSIME_COM_IID(CoreTextFontFamily)
MSIME_COM_IID(CoreTextFont)
MSIME_COM_IID(CoreTextFontFace)
MSIME_COM_IID(CoreTextLocalizedStrings)
MSIME_COM_IID(CoreTextFormat)
MSIME_COM_IID(CoreTextFormat1)
MSIME_COM_IID(CoreTextLayout)
MSIME_COM_IID(CoreTextLayout1)
MSIME_COM_IID(CoreTextLayout4)
MSIME_COM_IID(CoreTextInlineObject)
MSIME_COM_IID(CoreTextPixelSnapping)
MSIME_COM_IID(CoreTextRenderer)
MSIME_COM_IID(CoreTextTypography)
MSIME_COM_IID(CoreTextRenderingParams)
MSIME_COM_IID(CoreTextNumberSubstitution)
MSIME_COM_IID(CoreTextAnalysisSource)
MSIME_COM_IID(CoreTextFontFallback)
MSIME_COM_IID(CoreTextFontFallbackBuilder)

struct CoreTextFontCollection;
struct CoreTextFontFamily;
struct CoreTextFont;

struct CoreTextRenderingParams : public IUnknown
{
    using MsimeParent = IUnknown;
};
struct CoreTextTypography : public IUnknown
{
    using MsimeParent = IUnknown;
};
struct CoreTextNumberSubstitution : public IUnknown
{
    using MsimeParent = IUnknown;
};
struct CoreTextFontFace : public IUnknown
{
    using MsimeParent = IUnknown;
};

struct CoreTextLocalizedStrings : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual UINT32 STDMETHODCALLTYPE GetCount() = 0;
    virtual HRESULT STDMETHODCALLTYPE FindLocaleName(const WCHAR *localeName, UINT32 *index, BOOL *exists) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLocaleNameLength(UINT32 index, UINT32 *length) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 index, WCHAR *localeName, UINT32 size) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStringLength(UINT32 index, UINT32 *length) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetString(UINT32 index, WCHAR *stringBuffer, UINT32 size) = 0;
};

struct CoreTextFontList : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE GetFontCollection(CoreTextFontCollection **fontCollection) = 0;
    virtual UINT32 STDMETHODCALLTYPE GetFontCount() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFont(UINT32 index, CoreTextFont **font) = 0;
};

struct CoreTextFontFamily : public CoreTextFontList
{
    using MsimeParent = CoreTextFontList;
    virtual HRESULT STDMETHODCALLTYPE GetFamilyNames(CoreTextLocalizedStrings **names) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFirstMatchingFont(CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STRETCH stretch,
                                                           CORETEXT_FONT_STYLE style, CoreTextFont **matchingFont) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMatchingFonts(CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STRETCH stretch,
                                                       CORETEXT_FONT_STYLE style, CoreTextFontList **matchingFonts) = 0;
};

struct CoreTextFont : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE GetFontFamily(CoreTextFontFamily **fontFamily) = 0;
    virtual CORETEXT_FONT_WEIGHT STDMETHODCALLTYPE GetWeight() = 0;
    virtual CORETEXT_FONT_STRETCH STDMETHODCALLTYPE GetStretch() = 0;
    virtual CORETEXT_FONT_STYLE STDMETHODCALLTYPE GetStyle() = 0;
    virtual BOOL STDMETHODCALLTYPE IsSymbolFont() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFaceNames(CoreTextLocalizedStrings **names) = 0;
    virtual CORETEXT_FONT_SIMULATIONS STDMETHODCALLTYPE GetSimulations() = 0;
    virtual void STDMETHODCALLTYPE GetMetrics(CORETEXT_FONT_METRICS *fontMetrics) = 0;
    virtual HRESULT STDMETHODCALLTYPE HasCharacter(UINT32 unicodeValue, BOOL *exists) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateFontFace(CoreTextFontFace **fontFace) = 0;
};

struct CoreTextFontCollection : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual UINT32 STDMETHODCALLTYPE GetFontFamilyCount() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontFamily(UINT32 index, CoreTextFontFamily **fontFamily) = 0;
    virtual HRESULT STDMETHODCALLTYPE FindFamilyName(const WCHAR *familyName, UINT32 *index, BOOL *exists) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontFromFontFace(CoreTextFontFace *fontFace, CoreTextFont **font) = 0;
};

struct CoreTextInlineObject;
struct CoreTextFontFallback;

struct CoreTextFormat : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE SetTextAlignment(CORETEXT_TEXT_ALIGNMENT textAlignment) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetParagraphAlignment(CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetWordWrapping(CORETEXT_WORD_WRAPPING wordWrapping) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetReadingDirection(CORETEXT_READING_DIRECTION readingDirection) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFlowDirection(CORETEXT_FLOW_DIRECTION flowDirection) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetIncrementalTabStop(FLOAT incrementalTabStop) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetTrimming(const CORETEXT_TRIMMING *trimmingOptions,
                                                  CoreTextInlineObject *trimmingSign) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLineSpacing(CORETEXT_LINE_SPACING_METHOD lineSpacingMethod, FLOAT lineSpacing,
                                                     FLOAT baseline) = 0;
    virtual CORETEXT_TEXT_ALIGNMENT STDMETHODCALLTYPE GetTextAlignment() = 0;
    virtual CORETEXT_PARAGRAPH_ALIGNMENT STDMETHODCALLTYPE GetParagraphAlignment() = 0;
    virtual CORETEXT_WORD_WRAPPING STDMETHODCALLTYPE GetWordWrapping() = 0;
    virtual CORETEXT_READING_DIRECTION STDMETHODCALLTYPE GetReadingDirection() = 0;
    virtual CORETEXT_FLOW_DIRECTION STDMETHODCALLTYPE GetFlowDirection() = 0;
    virtual FLOAT STDMETHODCALLTYPE GetIncrementalTabStop() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTrimming(CORETEXT_TRIMMING *trimmingOptions,
                                                  CoreTextInlineObject **trimmingSign) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLineSpacing(CORETEXT_LINE_SPACING_METHOD *lineSpacingMethod, FLOAT *lineSpacing,
                                                     FLOAT *baseline) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontCollection(CoreTextFontCollection **fontCollection) = 0;
    virtual UINT32 STDMETHODCALLTYPE GetFontFamilyNameLength() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontFamilyName(WCHAR *fontFamilyName, UINT32 nameSize) = 0;
    virtual CORETEXT_FONT_WEIGHT STDMETHODCALLTYPE GetFontWeight() = 0;
    virtual CORETEXT_FONT_STYLE STDMETHODCALLTYPE GetFontStyle() = 0;
    virtual CORETEXT_FONT_STRETCH STDMETHODCALLTYPE GetFontStretch() = 0;
    virtual FLOAT STDMETHODCALLTYPE GetFontSize() = 0;
    virtual UINT32 STDMETHODCALLTYPE GetLocaleNameLength() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLocaleName(WCHAR *localeName, UINT32 nameSize) = 0;
};

struct CoreTextFormat1 : public CoreTextFormat
{
    using MsimeParent = CoreTextFormat;
    virtual HRESULT STDMETHODCALLTYPE SetFontFallback(CoreTextFontFallback *fontFallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontFallback(CoreTextFontFallback **fontFallback) = 0;
};

struct CoreTextRenderer;

struct CoreTextLayout : public CoreTextFormat
{
    using MsimeParent = CoreTextFormat;
    virtual HRESULT STDMETHODCALLTYPE SetMaxWidth(FLOAT maxWidth) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMaxHeight(FLOAT maxHeight) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFontCollection(CoreTextFontCollection *fontCollection,
                                                        CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFontFamilyName(const WCHAR *fontFamilyName, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFontWeight(CORETEXT_FONT_WEIGHT fontWeight, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFontStyle(CORETEXT_FONT_STYLE fontStyle, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFontStretch(CORETEXT_FONT_STRETCH fontStretch, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFontSize(FLOAT fontSize, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetUnderline(BOOL hasUnderline, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetStrikethrough(BOOL hasStrikethrough, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDrawingEffect(IUnknown *drawingEffect, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetInlineObject(CoreTextInlineObject *inlineObject,
                                                      CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetTypography(CoreTextTypography *typography, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLocaleName(const WCHAR *localeName, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual FLOAT STDMETHODCALLTYPE GetMaxWidth() = 0;
    virtual FLOAT STDMETHODCALLTYPE GetMaxHeight() = 0;
    using CoreTextFormat::GetFontCollection;
    using CoreTextFormat::GetFontFamilyName;
    using CoreTextFormat::GetFontFamilyNameLength;
    using CoreTextFormat::GetFontSize;
    using CoreTextFormat::GetFontStretch;
    using CoreTextFormat::GetFontStyle;
    using CoreTextFormat::GetFontWeight;
    using CoreTextFormat::GetLocaleName;
    using CoreTextFormat::GetLocaleNameLength;
    virtual HRESULT STDMETHODCALLTYPE GetFontCollection(UINT32 currentPosition, CoreTextFontCollection **fontCollection,
                                                        CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontFamilyNameLength(UINT32 currentPosition, UINT32 *nameLength,
                                                              CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontFamilyName(UINT32 currentPosition, WCHAR *fontFamilyName,
                                                        UINT32 nameSize, CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontWeight(UINT32 currentPosition, CORETEXT_FONT_WEIGHT *fontWeight,
                                                    CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontStyle(UINT32 currentPosition, CORETEXT_FONT_STYLE *fontStyle,
                                                   CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontStretch(UINT32 currentPosition, CORETEXT_FONT_STRETCH *fontStretch,
                                                     CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontSize(UINT32 currentPosition, FLOAT *fontSize,
                                                  CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUnderline(UINT32 currentPosition, BOOL *hasUnderline,
                                                   CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStrikethrough(UINT32 currentPosition, BOOL *hasStrikethrough,
                                                       CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDrawingEffect(UINT32 currentPosition, IUnknown **drawingEffect,
                                                       CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetInlineObject(UINT32 currentPosition, CoreTextInlineObject **inlineObject,
                                                      CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTypography(UINT32 currentPosition, CoreTextTypography **typography,
                                                    CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLocaleNameLength(UINT32 currentPosition, UINT32 *nameLength,
                                                          CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 currentPosition, WCHAR *localeName, UINT32 nameSize,
                                                    CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE Draw(void *clientDrawingContext, CoreTextRenderer *renderer, FLOAT originX,
                                           FLOAT originY) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLineMetrics(CORETEXT_LINE_METRICS *lineMetrics, UINT32 maxLineCount,
                                                     UINT32 *actualLineCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMetrics(CORETEXT_TEXT_METRICS *textMetrics) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetOverhangMetrics(CORETEXT_OVERHANG_METRICS *overhangs) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetClusterMetrics(CORETEXT_CLUSTER_METRICS *clusterMetrics, UINT32 maxClusterCount,
                                                        UINT32 *actualClusterCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE DetermineMinWidth(FLOAT *minWidth) = 0;
    virtual HRESULT STDMETHODCALLTYPE HitTestPoint(FLOAT pointX, FLOAT pointY, BOOL *isTrailingHit, BOOL *isInside,
                                                   CORETEXT_HIT_TEST_METRICS *hitTestMetrics) = 0;
    virtual HRESULT STDMETHODCALLTYPE HitTestTextPosition(UINT32 textPosition, BOOL isTrailingHit, FLOAT *pointX,
                                                          FLOAT *pointY, CORETEXT_HIT_TEST_METRICS *hitTestMetrics) = 0;
    virtual HRESULT STDMETHODCALLTYPE HitTestTextRange(UINT32 textPosition, UINT32 textLength, FLOAT originX,
                                                       FLOAT originY, CORETEXT_HIT_TEST_METRICS *hitTestMetrics,
                                                       UINT32 maxHitTestMetricsCount,
                                                       UINT32 *actualHitTestMetricsCount) = 0;
};

struct CoreTextLayout1 : public CoreTextLayout
{
    using MsimeParent = CoreTextLayout;
    virtual HRESULT STDMETHODCALLTYPE SetPairKerning(BOOL isPairKerningEnabled, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPairKerning(UINT32 currentPosition, BOOL *isPairKerningEnabled,
                                                     CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCharacterSpacing(FLOAT leadingSpacing, FLOAT trailingSpacing,
                                                          FLOAT minimumAdvanceWidth, CORETEXT_TEXT_RANGE textRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCharacterSpacing(UINT32 currentPosition, FLOAT *leadingSpacing,
                                                          FLOAT *trailingSpacing, FLOAT *minimumAdvanceWidth,
                                                          CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
};

struct CoreTextLayout4 : public CoreTextLayout1
{
    using MsimeParent = CoreTextLayout1;
    virtual HRESULT STDMETHODCALLTYPE SetFontAxisValues(const CORETEXT_FONT_AXIS_VALUE *fontAxisValues,
                                                        UINT32 fontAxisValueCount,
                                                        CORETEXT_TEXT_RANGE textRange) = 0;
    virtual UINT32 STDMETHODCALLTYPE GetFontAxisValueCount(UINT32 currentPosition) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFontAxisValues(UINT32 currentPosition,
                                                        CORETEXT_FONT_AXIS_VALUE *fontAxisValues,
                                                        UINT32 fontAxisValueCount,
                                                        CORETEXT_TEXT_RANGE *textRange = nullptr) = 0;
};

struct CoreTextPixelSnapping : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void *clientDrawingContext, BOOL *isDisabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentTransform(void *clientDrawingContext, CORETEXT_MATRIX *transform) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *clientDrawingContext, FLOAT *pixelsPerDip) = 0;
};

// 自定义渲染器：CoreTextLayout::Draw 不支持（返回 E_NOTIMPL），只为内联对象的 Draw 签名保留类型。
struct CoreTextRenderer : public CoreTextPixelSnapping
{
    using MsimeParent = CoreTextPixelSnapping;
};

struct CoreTextInlineObject : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE Draw(void *clientDrawingContext, CoreTextRenderer *renderer, FLOAT originX,
                                           FLOAT originY, BOOL isSideways, BOOL isRightToLeft,
                                           IUnknown *clientDrawingEffect) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMetrics(CORETEXT_INLINE_OBJECT_METRICS *metrics) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetOverhangMetrics(CORETEXT_OVERHANG_METRICS *overhangs) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetBreakConditions(CORETEXT_BREAK_CONDITION *breakConditionBefore,
                                                         CORETEXT_BREAK_CONDITION *breakConditionAfter) = 0;
};

struct CoreTextAnalysisSource : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 textPosition, const WCHAR **textString,
                                                        UINT32 *textLength) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 textPosition, const WCHAR **textString,
                                                            UINT32 *textLength) = 0;
    virtual CORETEXT_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 textPosition, UINT32 *textLength,
                                                    const WCHAR **localeName) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32 textPosition, UINT32 *textLength,
                                                            CoreTextNumberSubstitution **numberSubstitution) = 0;
};

struct CoreTextFontFallback : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE MapCharacters(CoreTextAnalysisSource *analysisSource, UINT32 textPosition,
                                                    UINT32 textLength, CoreTextFontCollection *baseFontCollection,
                                                    const WCHAR *baseFamilyName, CORETEXT_FONT_WEIGHT baseWeight,
                                                    CORETEXT_FONT_STYLE baseStyle, CORETEXT_FONT_STRETCH baseStretch,
                                                    UINT32 *mappedLength, CoreTextFont **mappedFont, FLOAT *scale) = 0;
};

struct CoreTextFontFallbackBuilder : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE AddMapping(const CORETEXT_UNICODE_RANGE *ranges, UINT32 rangesCount,
                                                 const WCHAR **targetFamilyNames, UINT32 targetFamilyNamesCount,
                                                 CoreTextFontCollection *fontCollection = nullptr,
                                                 const WCHAR *localeName = nullptr,
                                                 const WCHAR *baseFamilyName = nullptr, FLOAT scale = 1.0f) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddMappings(CoreTextFontFallback *fontFallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateFontFallback(CoreTextFontFallback **fontFallback) = 0;
};

struct CoreTextFactory : public IUnknown
{
    using MsimeParent = IUnknown;
    virtual HRESULT STDMETHODCALLTYPE GetSystemFontCollection(CoreTextFontCollection **fontCollection,
                                                              BOOL checkForUpdates = FALSE) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateTextFormat(const WCHAR *fontFamilyName,
                                                       CoreTextFontCollection *fontCollection,
                                                       CORETEXT_FONT_WEIGHT fontWeight, CORETEXT_FONT_STYLE fontStyle,
                                                       CORETEXT_FONT_STRETCH fontStretch, FLOAT fontSize,
                                                       const WCHAR *localeName, CoreTextFormat **textFormat) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateTypography(CoreTextTypography **typography) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateTextLayout(const WCHAR *string, UINT32 stringLength,
                                                       CoreTextFormat *textFormat, FLOAT maxWidth, FLOAT maxHeight,
                                                       CoreTextLayout **textLayout) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateGdiCompatibleTextLayout(const WCHAR *string, UINT32 stringLength,
                                                                    CoreTextFormat *textFormat, FLOAT layoutWidth,
                                                                    FLOAT layoutHeight, FLOAT pixelsPerDip,
                                                                    const CORETEXT_MATRIX *transform,
                                                                    BOOL useGdiNatural,
                                                                    CoreTextLayout **textLayout) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateEllipsisTrimmingSign(CoreTextFormat *textFormat,
                                                                 CoreTextInlineObject **trimmingSign) = 0;
};

struct CoreTextFactory1 : public CoreTextFactory
{
    using MsimeParent = CoreTextFactory;
};

struct CoreTextFactory2 : public CoreTextFactory1
{
    using MsimeParent = CoreTextFactory1;
    virtual HRESULT STDMETHODCALLTYPE GetSystemFontFallback(CoreTextFontFallback **fontFallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateFontFallbackBuilder(CoreTextFontFallbackBuilder **fontFallbackBuilder) = 0;
};

HRESULT CoreTextCreateFactory(CORETEXT_FACTORY_TYPE factoryType, REFIID iid, IUnknown **factory);
