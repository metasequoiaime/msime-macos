#pragma once

// CoreText compat 内部：字体解析与缓存、虚拟图标字体、格式属性、回退表。coretext_*.cpp 共用。
#include "apple_internal.h"

#include "msimeui/apple/AppleRef.h"

#include <cstdint>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace msimeui::apple::coretext
{
using msimeui::apple::AppleRef;

// ---- 字符串 --------------------------------------------------------------------------------
std::wstring ToWide(CFStringRef string);
CFStringRef CreateCFString(const std::wstring &text); // +1
std::wstring Lower(const std::wstring &text);

// ---- 字体族解析 ------------------------------------------------------------------------------
enum class FamilyKind
{
    Real,   // 系统里装了这个名字（或映射到的）字体族
    System, // 系统 UI 字体（Segoe UI 等映射到这里）
    Icon,   // 虚拟图标字体（Segoe Fluent Icons / Segoe MDL2 Assets）
};

struct ResolvedFamily
{
    FamilyKind kind = FamilyKind::Real;
    // Real：CoreText 字体族名；System/Icon：空。
    std::wstring ctFamily;
    // 能否用（名字不认识、也没有映射时为 false）。
    bool exists = false;
};

// Windows 字体族名 → macOS 上的字体族。不区分大小写。
ResolvedFamily ResolveFamily(const std::wstring &name);

// 转换 CoreText 字重与 CoreText kCTFontWeightTrait
double CoreTextWeightToCT(UINT32 weight);
CORETEXT_FONT_WEIGHT CTWeightToCoreText(double weight);

// 带回退链（级联列表）的字体。cascadeFamilies 是已解析的 CoreText 族名（空表示用系统默认级联）。
// 返回的 CTFont 由缓存持有（+0），进程内一直有效。
CTFontRef GetFont(const std::wstring &family, CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STYLE style,
                  CORETEXT_FONT_STRETCH stretch, FLOAT size, const std::vector<std::wstring> *cascadeFamilies = nullptr);
// 解析过的族（Real/System）在某字重下实际选中的字体描述的字重（CoreText 刻度）。
CORETEXT_FONT_WEIGHT MatchedWeight(const ResolvedFamily &family, CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STYLE style);
// 族内成员（GetFontCount / GetFont 用）：字重与样式。
struct FamilyMember
{
    CORETEXT_FONT_WEIGHT weight = CORETEXT_FONT_WEIGHT_NORMAL;
    CORETEXT_FONT_STYLE style = CORETEXT_FONT_STYLE_NORMAL;
    std::wstring faceName;
};
std::vector<FamilyMember> FamilyMembers(const ResolvedFamily &family);

// ---- 虚拟图标字体（coretext_symbols.mm） -----------------------------------------------------
// 图标字形的度量：advance 1em，ascent 1em，descent 0，lineGap 0（和 Segoe MDL2 Assets 一样，
// 整个 em 方框就是字形框，在框里居中的图标看起来就是居中的）。
constexpr float kIconAscentEm = 1.0f;
constexpr float kIconDescentEm = 0.0f;
bool IconHasCodepoint(UINT32 codepoint);
// 图标遮罩：emPixels × emPixels 的 DeviceGray 图（白 = 覆盖），符号居中放在方框里。+0，缓存持有。
CGImageRef IconMask(UINT32 codepoint, int emPixels);

// ---- 回退 ----------------------------------------------------------------------------------
struct FallbackMapping
{
    std::vector<CORETEXT_UNICODE_RANGE> ranges;
    std::vector<std::wstring> families;
};

class FontFallback final : public msimeui::apple::com::ComObject<CoreTextFontFallback>
{
  public:
    std::vector<FallbackMapping> mappings;
    bool includesSystem = false;

    HRESULT STDMETHODCALLTYPE MapCharacters(CoreTextAnalysisSource *analysisSource, UINT32 textPosition,
                                            UINT32 textLength, CoreTextFontCollection *baseFontCollection,
                                            const WCHAR *baseFamilyName, CORETEXT_FONT_WEIGHT baseWeight,
                                            CORETEXT_FONT_STYLE baseStyle, CORETEXT_FONT_STRETCH baseStretch,
                                            UINT32 *mappedLength, CoreTextFont **mappedFont, FLOAT *scale) override;

    // 级联列表：所有映射里存在的字体族，按顺序去重，已解析成 CoreText 族名。
    const std::vector<std::wstring> &CascadeFamilies();

  private:
    bool cascadeBuilt_ = false;
    std::vector<std::wstring> cascade_;
};

// 字体对象（collection / family / font）
HRESULT CreateSystemFontCollection(CoreTextFontCollection **collection);
HRESULT CreateFontObject(const std::wstring &familyName, CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STYLE style,
                         CoreTextFont **font);
HRESULT CreateFontObjectForCTFont(CTFontRef ctFont, CoreTextFont **font);

// ---- 格式属性 ------------------------------------------------------------------------------
struct FormatProps
{
    std::wstring family;
    AppleRef<CoreTextFontCollection> collection;
    CORETEXT_FONT_WEIGHT weight = CORETEXT_FONT_WEIGHT_NORMAL;
    CORETEXT_FONT_STYLE style = CORETEXT_FONT_STYLE_NORMAL;
    CORETEXT_FONT_STRETCH stretch = CORETEXT_FONT_STRETCH_NORMAL;
    FLOAT size = 12.0f;
    std::wstring locale;
    CORETEXT_TEXT_ALIGNMENT textAlignment = CORETEXT_TEXT_ALIGNMENT_LEADING;
    CORETEXT_PARAGRAPH_ALIGNMENT paragraphAlignment = CORETEXT_PARAGRAPH_ALIGNMENT_NEAR;
    CORETEXT_WORD_WRAPPING wordWrapping = CORETEXT_WORD_WRAPPING_WRAP;
    CORETEXT_READING_DIRECTION readingDirection = CORETEXT_READING_DIRECTION_LEFT_TO_RIGHT;
    CORETEXT_FLOW_DIRECTION flowDirection = CORETEXT_FLOW_DIRECTION_TOP_TO_BOTTOM;
    FLOAT incrementalTabStop = 0.0f; // 0 = 4 × 字号
    CORETEXT_TRIMMING trimming = {CORETEXT_TRIMMING_GRANULARITY_NONE, 0, 0};
    AppleRef<CoreTextInlineObject> trimmingSign;
    CORETEXT_LINE_SPACING_METHOD lineSpacingMethod = CORETEXT_LINE_SPACING_METHOD_DEFAULT;
    FLOAT lineSpacing = 0.0f;
    FLOAT baseline = 0.0f;
    AppleRef<CoreTextFontFallback> fallback;
};

// CoreTextFormat 的属性方法，TextFormat 与 TextLayout 共用。TextLayout 里带位置参数的同名重载由
// TextLayout 自己声明，这里的隐藏是有意的。
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Woverloaded-virtual"
template <class Base>
class FormatMethods : public Base
{
  public:
    FormatProps props;

    HRESULT STDMETHODCALLTYPE SetTextAlignment(CORETEXT_TEXT_ALIGNMENT value) override
    {
        if (value > CORETEXT_TEXT_ALIGNMENT_JUSTIFIED)
            return E_INVALIDARG;
        props.textAlignment = value;
        Changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetParagraphAlignment(CORETEXT_PARAGRAPH_ALIGNMENT value) override
    {
        if (value > CORETEXT_PARAGRAPH_ALIGNMENT_CENTER)
            return E_INVALIDARG;
        props.paragraphAlignment = value;
        Changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetWordWrapping(CORETEXT_WORD_WRAPPING value) override
    {
        if (value > CORETEXT_WORD_WRAPPING_CHARACTER)
            return E_INVALIDARG;
        props.wordWrapping = value;
        Changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetReadingDirection(CORETEXT_READING_DIRECTION value) override
    {
        props.readingDirection = value;
        Changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFlowDirection(CORETEXT_FLOW_DIRECTION value) override
    {
        props.flowDirection = value;
        Changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetIncrementalTabStop(FLOAT value) override
    {
        if (value <= 0.0f)
            return E_INVALIDARG;
        props.incrementalTabStop = value;
        Changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetTrimming(const CORETEXT_TRIMMING *options, CoreTextInlineObject *sign) override
    {
        if (!options)
            return E_INVALIDARG;
        props.trimming = *options;
        props.trimmingSign = sign;
        Changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetLineSpacing(CORETEXT_LINE_SPACING_METHOD method, FLOAT spacing,
                                             FLOAT baseline) override
    {
        if (method != CORETEXT_LINE_SPACING_METHOD_DEFAULT && spacing < 0.0f)
            return E_INVALIDARG;
        props.lineSpacingMethod = method;
        props.lineSpacing = spacing;
        props.baseline = baseline;
        Changed();
        return S_OK;
    }
    CORETEXT_TEXT_ALIGNMENT STDMETHODCALLTYPE GetTextAlignment() override
    {
        return props.textAlignment;
    }
    CORETEXT_PARAGRAPH_ALIGNMENT STDMETHODCALLTYPE GetParagraphAlignment() override
    {
        return props.paragraphAlignment;
    }
    CORETEXT_WORD_WRAPPING STDMETHODCALLTYPE GetWordWrapping() override
    {
        return props.wordWrapping;
    }
    CORETEXT_READING_DIRECTION STDMETHODCALLTYPE GetReadingDirection() override
    {
        return props.readingDirection;
    }
    CORETEXT_FLOW_DIRECTION STDMETHODCALLTYPE GetFlowDirection() override
    {
        return props.flowDirection;
    }
    FLOAT STDMETHODCALLTYPE GetIncrementalTabStop() override
    {
        return props.incrementalTabStop > 0.0f ? props.incrementalTabStop : props.size * 4.0f;
    }
    HRESULT STDMETHODCALLTYPE GetTrimming(CORETEXT_TRIMMING *options, CoreTextInlineObject **sign) override
    {
        if (options)
            *options = props.trimming;
        if (sign)
        {
            *sign = props.trimmingSign.Get();
            if (*sign)
                (*sign)->AddRef();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLineSpacing(CORETEXT_LINE_SPACING_METHOD *method, FLOAT *spacing,
                                             FLOAT *baseline) override
    {
        if (method)
            *method = props.lineSpacingMethod;
        if (spacing)
            *spacing = props.lineSpacing;
        if (baseline)
            *baseline = props.baseline;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFontCollection(CoreTextFontCollection **collection) override
    {
        if (!collection)
            return E_INVALIDARG;
        if (!props.collection)
            CreateSystemFontCollection(props.collection.GetAddressOf());
        return props.collection.CopyTo(collection);
    }
    UINT32 STDMETHODCALLTYPE GetFontFamilyNameLength() override
    {
        return static_cast<UINT32>(props.family.size());
    }
    HRESULT STDMETHODCALLTYPE GetFontFamilyName(WCHAR *name, UINT32 size) override
    {
        return CopyName(props.family, name, size);
    }
    CORETEXT_FONT_WEIGHT STDMETHODCALLTYPE GetFontWeight() override
    {
        return props.weight;
    }
    CORETEXT_FONT_STYLE STDMETHODCALLTYPE GetFontStyle() override
    {
        return props.style;
    }
    CORETEXT_FONT_STRETCH STDMETHODCALLTYPE GetFontStretch() override
    {
        return props.stretch;
    }
    FLOAT STDMETHODCALLTYPE GetFontSize() override
    {
        return props.size;
    }
    UINT32 STDMETHODCALLTYPE GetLocaleNameLength() override
    {
        return static_cast<UINT32>(props.locale.size());
    }
    HRESULT STDMETHODCALLTYPE GetLocaleName(WCHAR *name, UINT32 size) override
    {
        return CopyName(props.locale, name, size);
    }
    HRESULT STDMETHODCALLTYPE SetFontFallback(CoreTextFontFallback *fallback) override
    {
        props.fallback = fallback;
        Changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFontFallback(CoreTextFontFallback **fallback) override
    {
        if (!fallback)
            return E_INVALIDARG;
        *fallback = props.fallback.Get();
        if (*fallback)
            (*fallback)->AddRef();
        return S_OK;
    }

    static HRESULT CopyName(const std::wstring &value, WCHAR *name, UINT32 size)
    {
        if (!name || size < value.size() + 1)
        {
            if (name && size > 0)
                name[0] = 0;
            return E_NOT_SUFFICIENT_BUFFER;
        }
        std::wmemcpy(name, value.c_str(), value.size() + 1);
        return S_OK;
    }

  protected:
    virtual void Changed()
    {
    }
};

#pragma clang diagnostic pop

// 缓存的 TextFormat 主字体（带格式的回退链）
CTFontRef FormatPrimaryFont(const FormatProps &props);
const std::vector<std::wstring> *CascadeOf(const FormatProps &props);

// 省略号符号（CreateEllipsisTrimmingSign）
class EllipsisSign final : public msimeui::apple::com::ComObject<CoreTextInlineObject>
{
  public:
    explicit EllipsisSign(const FormatProps &props);
    HRESULT STDMETHODCALLTYPE Draw(void *, CoreTextRenderer *, FLOAT, FLOAT, BOOL, BOOL, IUnknown *) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(CORETEXT_INLINE_OBJECT_METRICS *metrics) override;
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(CORETEXT_OVERHANG_METRICS *overhangs) override
    {
        if (!overhangs)
            return E_INVALIDARG;
        *overhangs = {};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(CORETEXT_BREAK_CONDITION *before, CORETEXT_BREAK_CONDITION *after) override
    {
        if (before)
            *before = CORETEXT_BREAK_CONDITION_NEUTRAL;
        if (after)
            *after = CORETEXT_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

  private:
    CORETEXT_INLINE_OBJECT_METRICS metrics_ = {};
};

class TextFormat final : public FormatMethods<msimeui::apple::com::ComObject<CoreTextFormat1>>
{
};

HRESULT CreateTextLayout(const WCHAR *string, UINT32 length, CoreTextFormat *format, FLOAT maxWidth,
                         FLOAT maxHeight, CoreTextLayout **layout);
// 格式对象里的属性（compat 自己的 TextFormat / TextLayout），不是 compat 对象时返回 nullptr。
const FormatProps *PropsOf(CoreTextFormat *format);
} // namespace msimeui::apple::coretext
