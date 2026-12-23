// CoreTextLayout 在 CoreText 上的实现：属性按码点存、排版（断行、行高、对齐、省略）缓存到下次修改，
// 命中测试与度量按 CoreText 的语义换算，DrawTextLayout 按行画 CTRun。
#include "coretext_internal.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cwctype>

namespace msimeui::apple::coretext
{
namespace
{
CFStringRef EffectKey()
{
    return CFSTR("msimeui.coretext.effect");
}
CFStringRef UnderlineKey()
{
    return CFSTR("msimeui.coretext.underline");
}
CFStringRef StrikeKey()
{
    return CFSTR("msimeui.coretext.strike");
}
CFStringRef IconKey()
{
    return CFSTR("msimeui.coretext.icon");
}
CFStringRef IconSizeKey()
{
    return CFSTR("msimeui.coretext.iconsize");
}
CFStringRef InlineKey()
{
    return CFSTR("msimeui.coretext.inline");
}

constexpr double kUnbounded = 1.0e7;

bool IsNewline(wchar_t c)
{
    return c == L'\n' || c == L'\r' || c == 0x2028 || c == 0x2029 || c == 0x85;
}

bool IsWhitespace(wchar_t c)
{
    return c == L' ' || c == L'\t' || c == 0x3000 || c == 0x00A0 || (c >= 0x2000 && c <= 0x200A) || c == 0x205F;
}

bool IsWideBreakable(wchar_t c)
{
    return c >= 0x2E80;
}

double Finite(FLOAT value)
{
    return std::isfinite(value) && value < kUnbounded ? static_cast<double>(value) : kUnbounded;
}

struct CharAttr
{
    uint16_t family = 0;
    uint16_t locale = 0;
    FLOAT size = 12.0f;
    CORETEXT_FONT_WEIGHT weight = CORETEXT_FONT_WEIGHT_NORMAL;
    CORETEXT_FONT_STYLE style = CORETEXT_FONT_STYLE_NORMAL;
    CORETEXT_FONT_STRETCH stretch = CORETEXT_FONT_STRETCH_NORMAL;
    bool underline = false;
    bool strike = false;
    bool pairKerning = false;
    int32_t effect = -1;
    int32_t inlineObject = -1;
    int32_t typography = -1;
    FLOAT leading = 0.0f;
    FLOAT trailing = 0.0f;
    FLOAT minAdvance = 0.0f;

    bool SameRun(const CharAttr &o) const
    {
        return family == o.family && size == o.size && weight == o.weight && style == o.style &&
               stretch == o.stretch && underline == o.underline && strike == o.strike && effect == o.effect &&
               inlineObject == o.inlineObject;
    }
};

struct DelegateInfo
{
    CGFloat ascent = 0.0;
    CGFloat descent = 0.0;
    CGFloat width = 0.0;
};

CGFloat DelegateAscent(void *ref)
{
    return static_cast<DelegateInfo *>(ref)->ascent;
}
CGFloat DelegateDescent(void *ref)
{
    return static_cast<DelegateInfo *>(ref)->descent;
}
CGFloat DelegateWidth(void *ref)
{
    return static_cast<DelegateInfo *>(ref)->width;
}

struct Line
{
    UINT32 cpStart = 0;
    UINT32 cpLength = 0;   // 含换行符、被省略隐藏的文字
    UINT32 contentEnd = 0; // 可见内容的结束（不含换行；省略时为截断处）
    UINT32 trailingWhitespace = 0;
    UINT32 newlineLength = 0;
    CTLineRef line = nullptr; // 空行为 nullptr
    CFIndex indexOffset = 0;  // line 的字符串下标 + indexOffset = 整段 UTF-16 下标
    double x = 0.0;
    double top = 0.0;
    double height = 0.0;
    double baseline = 0.0;
    double width = 0.0;
    double widthWithWhitespace = 0.0;
    bool trimmed = false;
};
} // namespace

class TextLayout final : public FormatMethods<msimeui::apple::com::ComObject<CoreTextLayout4, CoreTextFormat1>>
{
  public:
    TextLayout(const FormatProps &format, const WCHAR *string, UINT32 length, FLOAT maxWidth, FLOAT maxHeight)
        : text_(string ? std::wstring(string, length) : std::wstring()), maxWidth_(maxWidth), maxHeight_(maxHeight)
    {
        props = format;
        families_.push_back(props.family);
        locales_.push_back(props.locale);
        CharAttr base;
        base.size = props.size;
        base.weight = props.weight;
        base.style = props.style;
        base.stretch = props.stretch;
        attrs_.assign(text_.size(), base);
    }

    ~TextLayout() override
    {
        ReleaseLines();
        ReleaseString();
    }

    // ---- 属性 ----------------------------------------------------------------------------------
    HRESULT STDMETHODCALLTYPE SetMaxWidth(FLOAT maxWidth) override
    {
        if (!(maxWidth >= 0.0f))
            return E_INVALIDARG;
        maxWidth_ = maxWidth;
        linesDirty_ = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMaxHeight(FLOAT maxHeight) override
    {
        if (!(maxHeight >= 0.0f))
            return E_INVALIDARG;
        maxHeight_ = maxHeight;
        linesDirty_ = true;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFontCollection(CoreTextFontCollection *, CORETEXT_TEXT_RANGE) override
    {
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFontFamilyName(const WCHAR *name, CORETEXT_TEXT_RANGE range) override
    {
        if (!name)
            return E_INVALIDARG;
        const uint16_t index = Intern(families_, name);
        return Apply(range, [&](CharAttr &a) { a.family = index; });
    }
    HRESULT STDMETHODCALLTYPE SetFontWeight(CORETEXT_FONT_WEIGHT weight, CORETEXT_TEXT_RANGE range) override
    {
        if (weight < 1 || weight > 999)
            return E_INVALIDARG;
        return Apply(range, [&](CharAttr &a) { a.weight = weight; });
    }
    HRESULT STDMETHODCALLTYPE SetFontStyle(CORETEXT_FONT_STYLE style, CORETEXT_TEXT_RANGE range) override
    {
        return Apply(range, [&](CharAttr &a) { a.style = style; });
    }
    HRESULT STDMETHODCALLTYPE SetFontStretch(CORETEXT_FONT_STRETCH stretch, CORETEXT_TEXT_RANGE range) override
    {
        return Apply(range, [&](CharAttr &a) { a.stretch = stretch; });
    }
    HRESULT STDMETHODCALLTYPE SetFontSize(FLOAT size, CORETEXT_TEXT_RANGE range) override
    {
        if (!(size > 0.0f))
            return E_INVALIDARG;
        return Apply(range, [&](CharAttr &a) { a.size = size; });
    }
    HRESULT STDMETHODCALLTYPE SetUnderline(BOOL value, CORETEXT_TEXT_RANGE range) override
    {
        return Apply(range, [&](CharAttr &a) { a.underline = value != FALSE; });
    }
    HRESULT STDMETHODCALLTYPE SetStrikethrough(BOOL value, CORETEXT_TEXT_RANGE range) override
    {
        return Apply(range, [&](CharAttr &a) { a.strike = value != FALSE; });
    }
    HRESULT STDMETHODCALLTYPE SetDrawingEffect(IUnknown *effect, CORETEXT_TEXT_RANGE range) override
    {
        // 只换颜色不影响排版：画的时候才解析颜色，所以只重建属性串（run 的切分可能变）。
        const int32_t index = effect ? InternObject(effects_, effect) : -1;
        return Apply(range, [&](CharAttr &a) { a.effect = index; });
    }
    HRESULT STDMETHODCALLTYPE SetInlineObject(CoreTextInlineObject *object, CORETEXT_TEXT_RANGE range) override
    {
        int32_t index = -1;
        if (object)
        {
            inlineObjects_.emplace_back(object);
            index = static_cast<int32_t>(inlineObjects_.size() - 1);
        }
        return Apply(range, [&](CharAttr &a) { a.inlineObject = index; });
    }
    HRESULT STDMETHODCALLTYPE SetTypography(CoreTextTypography *typography, CORETEXT_TEXT_RANGE range) override
    {
        const int32_t index = typography ? InternObject(typographies_, typography) : -1;
        return Apply(range, [&](CharAttr &a) { a.typography = index; });
    }
    HRESULT STDMETHODCALLTYPE SetLocaleName(const WCHAR *name, CORETEXT_TEXT_RANGE range) override
    {
        if (!name)
            return E_INVALIDARG;
        const uint16_t index = Intern(locales_, name);
        return Apply(range, [&](CharAttr &a) { a.locale = index; });
    }
    FLOAT STDMETHODCALLTYPE GetMaxWidth() override
    {
        return maxWidth_;
    }
    FLOAT STDMETHODCALLTYPE GetMaxHeight() override
    {
        return maxHeight_;
    }

    using FormatMethods::GetFontCollection;
    using FormatMethods::GetFontFamilyName;
    using FormatMethods::GetFontFamilyNameLength;
    using FormatMethods::GetFontSize;
    using FormatMethods::GetFontStretch;
    using FormatMethods::GetFontStyle;
    using FormatMethods::GetFontWeight;
    using FormatMethods::GetLocaleName;
    using FormatMethods::GetLocaleNameLength;

    HRESULT STDMETHODCALLTYPE GetFontCollection(UINT32 pos, CoreTextFontCollection **collection,
                                                CORETEXT_TEXT_RANGE *range) override
    {
        Query(pos, range, [](const CharAttr &, const CharAttr &) { return true; });
        return GetFontCollection(collection);
    }
    HRESULT STDMETHODCALLTYPE GetFontFamilyNameLength(UINT32 pos, UINT32 *length, CORETEXT_TEXT_RANGE *range) override
    {
        if (!length)
            return E_INVALIDARG;
        const CharAttr &a = Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.family == y.family; });
        *length = static_cast<UINT32>(families_[a.family].size());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFontFamilyName(UINT32 pos, WCHAR *name, UINT32 size, CORETEXT_TEXT_RANGE *range) override
    {
        const CharAttr &a = Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.family == y.family; });
        return CopyName(families_[a.family], name, size);
    }
    HRESULT STDMETHODCALLTYPE GetFontWeight(UINT32 pos, CORETEXT_FONT_WEIGHT *value, CORETEXT_TEXT_RANGE *range) override
    {
        if (!value)
            return E_INVALIDARG;
        *value = Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.weight == y.weight; }).weight;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFontStyle(UINT32 pos, CORETEXT_FONT_STYLE *value, CORETEXT_TEXT_RANGE *range) override
    {
        if (!value)
            return E_INVALIDARG;
        *value = Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.style == y.style; }).style;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFontStretch(UINT32 pos, CORETEXT_FONT_STRETCH *value, CORETEXT_TEXT_RANGE *range) override
    {
        if (!value)
            return E_INVALIDARG;
        *value =
            Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.stretch == y.stretch; }).stretch;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFontSize(UINT32 pos, FLOAT *value, CORETEXT_TEXT_RANGE *range) override
    {
        if (!value)
            return E_INVALIDARG;
        *value = Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.size == y.size; }).size;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetUnderline(UINT32 pos, BOOL *value, CORETEXT_TEXT_RANGE *range) override
    {
        if (!value)
            return E_INVALIDARG;
        *value =
            Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.underline == y.underline; }).underline;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStrikethrough(UINT32 pos, BOOL *value, CORETEXT_TEXT_RANGE *range) override
    {
        if (!value)
            return E_INVALIDARG;
        *value = Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.strike == y.strike; }).strike;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDrawingEffect(UINT32 pos, IUnknown **effect, CORETEXT_TEXT_RANGE *range) override
    {
        if (!effect)
            return E_INVALIDARG;
        const int32_t index =
            Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.effect == y.effect; }).effect;
        *effect = index >= 0 ? effects_[static_cast<size_t>(index)].Get() : nullptr;
        if (*effect)
            (*effect)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetInlineObject(UINT32 pos, CoreTextInlineObject **object,
                                              CORETEXT_TEXT_RANGE *range) override
    {
        if (!object)
            return E_INVALIDARG;
        const int32_t index =
            Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.inlineObject == y.inlineObject; })
                .inlineObject;
        *object = index >= 0 ? inlineObjects_[static_cast<size_t>(index)].Get() : nullptr;
        if (*object)
            (*object)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTypography(UINT32 pos, CoreTextTypography **typography,
                                            CORETEXT_TEXT_RANGE *range) override
    {
        if (!typography)
            return E_INVALIDARG;
        const int32_t index =
            Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.typography == y.typography; })
                .typography;
        *typography = index >= 0 ? typographies_[static_cast<size_t>(index)].Get() : nullptr;
        if (*typography)
            (*typography)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLocaleNameLength(UINT32 pos, UINT32 *length, CORETEXT_TEXT_RANGE *range) override
    {
        if (!length)
            return E_INVALIDARG;
        const CharAttr &a = Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.locale == y.locale; });
        *length = static_cast<UINT32>(locales_[a.locale].size());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 pos, WCHAR *name, UINT32 size, CORETEXT_TEXT_RANGE *range) override
    {
        const CharAttr &a = Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.locale == y.locale; });
        return CopyName(locales_[a.locale], name, size);
    }
    HRESULT STDMETHODCALLTYPE SetPairKerning(BOOL enabled, CORETEXT_TEXT_RANGE range) override
    {
        return Apply(range, [&](CharAttr &a) { a.pairKerning = enabled != FALSE; });
    }
    HRESULT STDMETHODCALLTYPE GetPairKerning(UINT32 pos, BOOL *enabled, CORETEXT_TEXT_RANGE *range) override
    {
        if (!enabled)
            return E_INVALIDARG;
        *enabled = Query(pos, range, [](const CharAttr &x, const CharAttr &y) { return x.pairKerning == y.pairKerning; })
                       .pairKerning;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFontAxisValues(const CORETEXT_FONT_AXIS_VALUE *values, UINT32 count,
                                                CORETEXT_TEXT_RANGE range) override
    {
        if (!values && count > 0)
            return E_INVALIDARG;
        for (UINT32 i = 0; i < count; ++i)
        {
            if (values[i].axisTag != CORETEXT_FONT_AXIS_TAG_WEIGHT)
                continue;
            const float weight = std::clamp(values[i].value, 1.0f, 999.0f);
            const HRESULT hr = Apply(range, [&](CharAttr &a) { a.weight = static_cast<CORETEXT_FONT_WEIGHT>(weight); });
            if (FAILED(hr))
                return hr;
        }
        return S_OK;
    }
    UINT32 STDMETHODCALLTYPE GetFontAxisValueCount(UINT32) override
    {
        return 1;
    }
    HRESULT STDMETHODCALLTYPE GetFontAxisValues(UINT32 pos, CORETEXT_FONT_AXIS_VALUE *values, UINT32 count,
                                                CORETEXT_TEXT_RANGE *range) override
    {
        if (!values || count < 1)
            return E_INVALIDARG;
        const CharAttr &a = Query(pos, range, [](const CharAttr &, const CharAttr &) { return true; });
        values[0] = {CORETEXT_FONT_AXIS_TAG_WEIGHT, static_cast<float>(a.weight)};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetCharacterSpacing(FLOAT leading, FLOAT trailing, FLOAT minimumAdvance,
                                                  CORETEXT_TEXT_RANGE range) override
    {
        if (minimumAdvance < 0.0f)
            return E_INVALIDARG;
        return Apply(range, [&](CharAttr &a) {
            a.leading = leading;
            a.trailing = trailing;
            a.minAdvance = minimumAdvance;
        });
    }
    HRESULT STDMETHODCALLTYPE GetCharacterSpacing(UINT32 pos, FLOAT *leading, FLOAT *trailing, FLOAT *minimumAdvance,
                                                  CORETEXT_TEXT_RANGE *range) override
    {
        if (!leading || !trailing || !minimumAdvance)
            return E_INVALIDARG;
        const CharAttr &a = Query(pos, range, [](const CharAttr &x, const CharAttr &y) {
            return x.leading == y.leading && x.trailing == y.trailing && x.minAdvance == y.minAdvance;
        });
        *leading = a.leading;
        *trailing = a.trailing;
        *minimumAdvance = a.minAdvance;
        return S_OK;
    }

    // ---- 度量与命中测试 ------------------------------------------------------------------------
    HRESULT STDMETHODCALLTYPE Draw(void *, CoreTextRenderer *, FLOAT, FLOAT) override
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetLineMetrics(CORETEXT_LINE_METRICS *metrics, UINT32 maxLineCount,
                                             UINT32 *actualLineCount) override
    {
        Build();
        if (actualLineCount)
            *actualLineCount = static_cast<UINT32>(lines_.size());
        if (!metrics || maxLineCount < lines_.size())
            return E_NOT_SUFFICIENT_BUFFER;
        for (size_t i = 0; i < lines_.size(); ++i)
        {
            const Line &line = lines_[i];
            metrics[i].length = line.cpLength;
            metrics[i].trailingWhitespaceLength = line.trailingWhitespace + line.newlineLength;
            metrics[i].newlineLength = line.newlineLength;
            metrics[i].height = static_cast<FLOAT>(line.height);
            metrics[i].baseline = static_cast<FLOAT>(line.baseline);
            metrics[i].isTrimmed = line.trimmed ? TRUE : FALSE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetMetrics(CORETEXT_TEXT_METRICS *metrics) override
    {
        if (!metrics)
            return E_INVALIDARG;
        Build();
        double left = lines_.empty() ? 0.0 : DBL_MAX;
        double width = 0.0;
        double widthWithWhitespace = 0.0;
        for (const Line &line : lines_)
        {
            left = std::min(left, line.x);
            width = std::max(width, line.width);
            widthWithWhitespace = std::max(widthWithWhitespace, line.widthWithWhitespace);
        }
        metrics->left = static_cast<FLOAT>(left);
        metrics->top = static_cast<FLOAT>(yOffset_);
        metrics->width = static_cast<FLOAT>(width);
        metrics->widthIncludingTrailingWhitespace = static_cast<FLOAT>(widthWithWhitespace);
        metrics->height = static_cast<FLOAT>(contentHeight_);
        metrics->layoutWidth = maxWidth_;
        metrics->layoutHeight = maxHeight_;
        metrics->maxBidiReorderingDepth = 1;
        metrics->lineCount = static_cast<UINT32>(lines_.size());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(CORETEXT_OVERHANG_METRICS *overhangs) override
    {
        if (!overhangs)
            return E_INVALIDARG;
        Build();
        CGRect ink = CGRectNull;
        for (const Line &line : lines_)
        {
            if (!line.line)
                continue;
            CGRect bounds = CTLineGetImageBounds(line.line, nullptr);
            if (CGRectIsNull(bounds) || CGRectIsEmpty(bounds))
            {
                // 内联对象、图标：用排版框
                CGFloat ascent = 0, descent = 0;
                const double w = CTLineGetTypographicBounds(line.line, &ascent, &descent, nullptr);
                if (w <= 0.0)
                    continue;
                bounds = CGRectMake(0, -descent, w, ascent + descent);
            }
            const double baselineY = yOffset_ + line.top + line.baseline;
            const CGRect rect = CGRectMake(line.x + bounds.origin.x, baselineY - CGRectGetMaxY(bounds),
                                           bounds.size.width, bounds.size.height);
            ink = CGRectUnion(ink, rect);
        }
        if (CGRectIsNull(ink))
        {
            *overhangs = {};
            return S_OK;
        }
        overhangs->left = static_cast<FLOAT>(-CGRectGetMinX(ink));
        overhangs->top = static_cast<FLOAT>(-CGRectGetMinY(ink));
        overhangs->right = static_cast<FLOAT>(CGRectGetMaxX(ink) - maxWidth_);
        overhangs->bottom = static_cast<FLOAT>(CGRectGetMaxY(ink) - maxHeight_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetClusterMetrics(CORETEXT_CLUSTER_METRICS *metrics, UINT32 maxCount,
                                                UINT32 *actualCount) override
    {
        Build();
        std::vector<CORETEXT_CLUSTER_METRICS> clusters;
        CollectClusters(clusters);
        if (actualCount)
            *actualCount = static_cast<UINT32>(clusters.size());
        if (!metrics || maxCount < clusters.size())
            return clusters.empty() ? S_OK : E_NOT_SUFFICIENT_BUFFER;
        std::copy(clusters.begin(), clusters.end(), metrics);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DetermineMinWidth(FLOAT *minWidth) override
    {
        if (!minWidth)
            return E_INVALIDARG;
        Build();
        std::vector<CORETEXT_CLUSTER_METRICS> clusters;
        CollectClusters(clusters);
        double best = 0.0;
        double current = 0.0;
        for (const auto &cluster : clusters)
        {
            if (!cluster.isWhitespace && !cluster.isNewline)
                current += cluster.width;
            best = std::max(best, current);
            if (cluster.canWrapLineAfter)
                current = 0.0;
        }
        *minWidth = static_cast<FLOAT>(best);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE HitTestPoint(FLOAT pointX, FLOAT pointY, BOOL *isTrailingHit, BOOL *isInside,
                                           CORETEXT_HIT_TEST_METRICS *metrics) override
    {
        if (!isTrailingHit || !isInside || !metrics)
            return E_INVALIDARG;
        Build();
        const double ly = pointY - yOffset_;
        size_t index = 0;
        bool inside = ly >= 0.0 && ly < contentHeight_;
        if (ly >= 0.0)
        {
            index = lines_.size() - 1;
            for (size_t i = 0; i < lines_.size(); ++i)
            {
                if (ly < lines_[i].top + lines_[i].height)
                {
                    index = i;
                    break;
                }
            }
        }
        const Line &line = lines_[index];
        const double lx = pointX - line.x;
        if (lx < 0.0 || lx > line.widthWithWhitespace)
            inside = false;
        UINT32 clusterStart = line.cpStart;
        UINT32 clusterEnd = line.cpStart;
        bool trailing = false;
        if (line.contentEnd > line.cpStart && line.line)
        {
            CFIndex ctIndex = CTLineGetStringIndexForPosition(line.line, CGPointMake(lx, 0.0));
            UINT32 c = ctIndex == kCFNotFound ? line.cpStart : CpAt(ctIndex + line.indexOffset);
            c = std::clamp(c, line.cpStart, line.contentEnd);
            if (c >= line.contentEnd || (c > line.cpStart && lx < Offset(line, c)))
            {
                ClusterBefore(c, clusterStart, clusterEnd);
                trailing = true;
            }
            else
            {
                ClusterAt(c, clusterStart, clusterEnd);
            }
            clusterStart = std::max(clusterStart, line.cpStart);
            clusterEnd = std::min(clusterEnd, line.contentEnd);
        }
        else
        {
            clusterEnd = line.cpStart + line.newlineLength;
            if (clusterEnd > line.cpStart + line.cpLength)
                clusterEnd = line.cpStart + line.cpLength;
        }
        *isTrailingHit = trailing ? TRUE : FALSE;
        *isInside = inside ? TRUE : FALSE;
        FillHitMetrics(line, clusterStart, clusterEnd, metrics);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE HitTestTextPosition(UINT32 textPosition, BOOL isTrailingHit, FLOAT *pointX,
                                                  FLOAT *pointY, CORETEXT_HIT_TEST_METRICS *metrics) override
    {
        if (!pointX || !pointY || !metrics)
            return E_INVALIDARG;
        Build();
        const UINT32 n = static_cast<UINT32>(text_.size());
        const UINT32 pos = std::min(textPosition, n);
        const Line &line = LineFor(pos);
        UINT32 start = pos;
        UINT32 end = pos;
        if (pos < line.contentEnd)
        {
            ClusterAt(pos, start, end);
            start = std::max(start, line.cpStart);
            end = std::min(end, line.contentEnd);
        }
        else if (pos < line.cpStart + line.cpLength)
        {
            // 换行符或被省略隐藏的部分：落在可见内容的末尾
            start = pos;
            end = std::min(pos + 1, line.cpStart + line.cpLength);
            if (pos >= line.cpStart + line.cpLength - line.newlineLength)
                end = line.cpStart + line.cpLength;
        }
        FillHitMetrics(line, start, end, metrics);
        *pointX = isTrailingHit ? metrics->left + metrics->width : metrics->left;
        *pointY = metrics->top;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE HitTestTextRange(UINT32 textPosition, UINT32 textLength, FLOAT originX, FLOAT originY,
                                               CORETEXT_HIT_TEST_METRICS *metrics, UINT32 maxCount,
                                               UINT32 *actualCount) override
    {
        if (!actualCount)
            return E_INVALIDARG;
        Build();
        const UINT32 n = static_cast<UINT32>(text_.size());
        const UINT32 start = std::min(textPosition, n);
        const UINT32 end = textLength > n - start ? n : start + textLength;
        std::vector<CORETEXT_HIT_TEST_METRICS> rects;
        if (start == end)
        {
            CORETEXT_HIT_TEST_METRICS m = {};
            FLOAT x = 0, y = 0;
            HitTestTextPosition(start, FALSE, &x, &y, &m);
            m.width = 0.0f;
            m.length = 0;
            rects.push_back(m);
        }
        else
        {
            for (const Line &line : lines_)
            {
                const UINT32 lineEnd = line.cpStart + line.cpLength;
                if (lineEnd <= start || line.cpStart >= end)
                    continue;
                const UINT32 s = std::max(start, line.cpStart);
                const UINT32 e = std::min(end, lineEnd);
                const double left = Offset(line, std::min(s, line.contentEnd));
                const double right = Offset(line, std::min(e, line.contentEnd));
                CORETEXT_HIT_TEST_METRICS m = {};
                m.textPosition = s;
                m.length = e - s;
                m.left = static_cast<FLOAT>(line.x + std::min(left, right));
                m.top = static_cast<FLOAT>(yOffset_ + line.top);
                m.width = static_cast<FLOAT>(std::fabs(right - left));
                m.height = static_cast<FLOAT>(line.height);
                m.isText = TRUE;
                m.isTrimmed = line.trimmed && e > line.contentEnd ? TRUE : FALSE;
                rects.push_back(m);
            }
        }
        for (auto &m : rects)
        {
            m.left += originX;
            m.top += originY;
        }
        *actualCount = static_cast<UINT32>(rects.size());
        if (!metrics || maxCount < rects.size())
            return E_NOT_SUFFICIENT_BUFFER;
        std::copy(rects.begin(), rects.end(), metrics);
        return S_OK;
    }

    // ---- 绘制 ----------------------------------------------------------------------------------
    void Render(CGContextRef context, FLOAT originX, FLOAT originY, const TextDrawOptions &options)
    {
        if (!context)
            return;
        Build();
        const CGAffineTransform device = CGContextGetUserSpaceToDeviceSpaceTransform(context);
        const double deviceScale = std::sqrt(std::fabs(device.a * device.d - device.b * device.c));
        CGContextSaveGState(context);
        if (options.clip)
        {
            CGContextClipToRect(context,
                                CGRectMake(originX, originY, std::min(Finite(maxWidth_), 1.0e6),
                                           std::min(Finite(maxHeight_), 1.0e6)));
        }
        if (!options.antialias)
        {
            CGContextSetShouldAntialias(context, false);
            CGContextSetShouldSmoothFonts(context, false);
        }
        CGContextSetFillColorSpace(context, SrgbColorSpace());
        CGContextSetTextDrawingMode(context, kCGTextFill);
        const CGRect clipBounds = CGContextGetClipBoundingBox(context);
        for (const Line &line : lines_)
        {
            if (!line.line)
                continue;
            const double top = originY + yOffset_ + line.top;
            if (top > CGRectGetMaxY(clipBounds) || top + line.height < CGRectGetMinY(clipBounds))
                continue;
            CGContextSaveGState(context);
            CGContextTranslateCTM(context, originX + line.x, top + line.baseline);
            CGContextScaleCTM(context, 1.0, -1.0);
            CGContextSetTextMatrix(context, CGAffineTransformIdentity);
            CFArrayRef runs = CTLineGetGlyphRuns(line.line);
            const CFIndex runCount = CFArrayGetCount(runs);
            for (CFIndex r = 0; r < runCount; ++r)
            {
                auto run = static_cast<CTRunRef>(CFArrayGetValueAtIndex(runs, r));
                DrawRun(context, run, options, deviceScale);
            }
            CGContextRestoreGState(context);
        }
        CGContextRestoreGState(context);
    }

    const FormatProps &Props() const
    {
        return props;
    }

  protected:
    void Changed() override
    {
        stringDirty_ = true;
        linesDirty_ = true;
    }

  private:
    // ---- 属性存取 ----------------------------------------------------------------------------
    static uint16_t Intern(std::vector<std::wstring> &pool, const WCHAR *value)
    {
        const std::wstring text = value;
        for (size_t i = 0; i < pool.size(); ++i)
            if (pool[i] == text)
                return static_cast<uint16_t>(i);
        pool.push_back(text);
        return static_cast<uint16_t>(pool.size() - 1);
    }
    template <class T>
    static int32_t InternObject(std::vector<AppleRef<T>> &pool, T *object)
    {
        for (size_t i = 0; i < pool.size(); ++i)
            if (pool[i].Get() == object)
                return static_cast<int32_t>(i);
        pool.emplace_back(object);
        return static_cast<int32_t>(pool.size() - 1);
    }

    template <class F>
    HRESULT Apply(CORETEXT_TEXT_RANGE range, F &&change)
    {
        const UINT32 n = static_cast<UINT32>(text_.size());
        if (range.startPosition >= n)
            return S_OK;
        const UINT32 end = range.length > n - range.startPosition ? n : range.startPosition + range.length;
        for (UINT32 i = range.startPosition; i < end; ++i)
            change(attrs_[i]);
        stringDirty_ = true;
        linesDirty_ = true;
        return S_OK;
    }

    template <class Same>
    const CharAttr &Query(UINT32 pos, CORETEXT_TEXT_RANGE *range, Same &&same)
    {
        const UINT32 n = static_cast<UINT32>(text_.size());
        if (n == 0)
        {
            static thread_local CharAttr fallback;
            fallback = CharAttr();
            fallback.size = props.size;
            fallback.weight = props.weight;
            fallback.style = props.style;
            fallback.stretch = props.stretch;
            if (range)
                *range = {0, UINT32_MAX};
            return fallback;
        }
        if (pos >= n)
        {
            if (range)
                *range = {n, UINT32_MAX - n};
            return attrs_[n - 1];
        }
        UINT32 start = pos;
        while (start > 0 && same(attrs_[start - 1], attrs_[pos]))
            --start;
        UINT32 end = pos + 1;
        while (end < n && same(attrs_[end], attrs_[pos]))
            ++end;
        if (range)
            *range = {start, end - start};
        return attrs_[pos];
    }

    // ---- 属性串 ------------------------------------------------------------------------------
    void ReleaseString()
    {
        if (typesetter_)
            CFRelease(typesetter_);
        if (attributed_)
            CFRelease(attributed_);
        typesetter_ = nullptr;
        attributed_ = nullptr;
        for (CTRunDelegateRef delegate : delegates_)
            CFRelease(delegate);
        delegates_.clear();
    }

    void ReleaseLines()
    {
        for (Line &line : lines_)
            if (line.line)
                CFRelease(line.line);
        lines_.clear();
    }

    CTRunDelegateRef MakeDelegate(CGFloat ascent, CGFloat descent, CGFloat width)
    {
        delegateInfo_.push_back(std::make_unique<DelegateInfo>(DelegateInfo{ascent, descent, width}));
        CTRunDelegateCallbacks callbacks = {};
        callbacks.version = kCTRunDelegateCurrentVersion;
        callbacks.getAscent = DelegateAscent;
        callbacks.getDescent = DelegateDescent;
        callbacks.getWidth = DelegateWidth;
        CTRunDelegateRef delegate = CTRunDelegateCreate(&callbacks, delegateInfo_.back().get());
        delegates_.push_back(delegate);
        return delegate;
    }

    const ResolvedFamily &FamilyResolved(uint16_t index)
    {
        while (resolved_.size() < families_.size())
            resolved_.push_back(ResolveFamily(families_[resolved_.size()]));
        return resolved_[index];
    }

    CTFontRef FontFor(const CharAttr &a)
    {
        return GetFont(families_[a.family], a.weight, a.style, a.stretch, a.size, CascadeOf(props));
    }

    void BuildString()
    {
        // 新的属性串重建所有行，行里的 CTLine 引用旧的 delegate，先释放行。
        ReleaseLines();
        ReleaseString();
        delegateInfo_.clear();
        const UINT32 n = static_cast<UINT32>(text_.size());
        u16Of_.assign(n + 1, 0);
        std::u16string units;
        units.reserve(n);
        std::vector<bool> icon(n, false);
        for (UINT32 i = 0; i < n; ++i)
        {
            u16Of_[i] = static_cast<CFIndex>(units.size());
            char32_t cp = static_cast<char32_t>(text_[i]);
            if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
                cp = 0xFFFD;
            const CharAttr &a = attrs_[i];
            if (a.inlineObject < 0 && FamilyResolved(a.family).kind == FamilyKind::Icon &&
                IconHasCodepoint(static_cast<UINT32>(cp)))
            {
                icon[i] = true;
            }
            if (a.inlineObject >= 0 || icon[i])
            {
                units.push_back(u'\uFFFC');
                if (cp >= 0x10000)
                    units.push_back(u'\uFFFC');
            }
            else if (cp >= 0x10000)
            {
                const char32_t v = cp - 0x10000;
                units.push_back(static_cast<char16_t>(0xD800 + (v >> 10)));
                units.push_back(static_cast<char16_t>(0xDC00 + (v & 0x3FF)));
            }
            else
            {
                units.push_back(static_cast<char16_t>(cp));
            }
        }
        u16Of_[n] = static_cast<CFIndex>(units.size());
        cpAtU16_.assign(units.size() + 1, n);
        for (UINT32 i = 0; i < n; ++i)
            for (CFIndex u = u16Of_[i]; u < u16Of_[i + 1]; ++u)
                cpAtU16_[static_cast<size_t>(u)] = i;

        string_.reset(CFStringCreateWithCharacters(nullptr, reinterpret_cast<const UniChar *>(units.data()),
                                                   static_cast<CFIndex>(units.size())));
        attributed_ = CFAttributedStringCreateMutable(nullptr, 0);
        CFAttributedStringReplaceString(attributed_, CFRangeMake(0, 0), string_.get());
        CFAttributedStringBeginEditing(attributed_);

        // 段落样式：制表位、书写方向
        {
            const CGFloat tab = GetIncrementalTabStop();
            CTWritingDirection direction = kCTWritingDirectionLeftToRight;
            CTParagraphStyleSetting settings[] = {
                {kCTParagraphStyleSpecifierDefaultTabInterval, sizeof(tab), &tab},
                {kCTParagraphStyleSpecifierBaseWritingDirection, sizeof(direction), &direction},
            };
            CFArrayRef emptyTabs = CFArrayCreate(nullptr, nullptr, 0, &kCFTypeArrayCallBacks);
            CTParagraphStyleSetting all[3] = {settings[0], settings[1],
                                              {kCTParagraphStyleSpecifierTabStops, sizeof(emptyTabs), &emptyTabs}};
            CTParagraphStyleRef paragraph = CTParagraphStyleCreate(all, 3);
            CFAttributedStringSetAttribute(attributed_, CFRangeMake(0, static_cast<CFIndex>(units.size())),
                                           kCTParagraphStyleAttributeName, paragraph);
            CFRelease(paragraph);
            CFRelease(emptyTabs);
        }

        UINT32 i = 0;
        while (i < n)
        {
            UINT32 j = i + 1;
            if (!icon[i] && attrs_[i].inlineObject < 0)
            {
                while (j < n && !icon[j] && attrs_[j].inlineObject < 0 && attrs_[j].SameRun(attrs_[i]))
                    ++j;
            }
            const CharAttr &a = attrs_[i];
            const CFRange range = CFRangeMake(u16Of_[i], u16Of_[j] - u16Of_[i]);
            CTFontRef font = icon[i] ? GetFont(L"Segoe UI", a.weight, a.style, a.stretch, a.size) : FontFor(a);
            CFAttributedStringSetAttribute(attributed_, range, kCTFontAttributeName, font);
            CFAttributedStringSetAttribute(attributed_, range, kCTForegroundColorFromContextAttributeName,
                                           kCFBooleanTrue);
            if (a.effect >= 0)
            {
                const int value = a.effect;
                CFNumberRef number = CFNumberCreate(nullptr, kCFNumberIntType, &value);
                CFAttributedStringSetAttribute(attributed_, range, EffectKey(), number);
                CFRelease(number);
            }
            if (a.underline)
                CFAttributedStringSetAttribute(attributed_, range, UnderlineKey(), kCFBooleanTrue);
            if (a.strike)
                CFAttributedStringSetAttribute(attributed_, range, StrikeKey(), kCFBooleanTrue);
            if (icon[i])
            {
                const CGFloat em = a.size;
                CTRunDelegateRef delegate = MakeDelegate(em * kIconAscentEm, em * kIconDescentEm, em);
                CFAttributedStringSetAttribute(attributed_, range, kCTRunDelegateAttributeName, delegate);
                const int value = static_cast<int>(text_[i]);
                CFNumberRef number = CFNumberCreate(nullptr, kCFNumberIntType, &value);
                CFAttributedStringSetAttribute(attributed_, range, IconKey(), number);
                CFRelease(number);
                const double size = a.size;
                CFNumberRef sizeNumber = CFNumberCreate(nullptr, kCFNumberDoubleType, &size);
                CFAttributedStringSetAttribute(attributed_, range, IconSizeKey(), sizeNumber);
                CFRelease(sizeNumber);
            }
            else if (a.inlineObject >= 0)
            {
                // 内联对象占整个范围：范围的第一个码元带对象的度量，其余宽度为 0。
                const bool first = i == 0 || attrs_[i - 1].inlineObject != a.inlineObject;
                CORETEXT_INLINE_OBJECT_METRICS m = {};
                if (first)
                    inlineObjects_[static_cast<size_t>(a.inlineObject)]->GetMetrics(&m);
                CTRunDelegateRef delegate = MakeDelegate(m.baseline, std::max(m.height - m.baseline, 0.0f), m.width);
                CFAttributedStringSetAttribute(attributed_, CFRangeMake(range.location, 1), kCTRunDelegateAttributeName,
                                               delegate);
                if (range.length > 1)
                {
                    CTRunDelegateRef zero = MakeDelegate(0, 0, 0);
                    CFAttributedStringSetAttribute(attributed_, CFRangeMake(range.location + 1, range.length - 1),
                                                   kCTRunDelegateAttributeName, zero);
                }
                const int value = a.inlineObject;
                CFNumberRef number = CFNumberCreate(nullptr, kCFNumberIntType, &value);
                CFAttributedStringSetAttribute(attributed_, range, InlineKey(), number);
                CFRelease(number);
            }
            i = j;
        }
        // 字间距：字符 i 后面加 trailing(i) + leading(i+1)
        for (UINT32 k = 0; k < n; ++k)
        {
            double kern = attrs_[k].trailing;
            if (k + 1 < n && !IsNewline(text_[k + 1]))
                kern += attrs_[k + 1].leading;
            if (!attrs_[k].pairKerning && kern == 0.0)
                continue;
            if (kern != 0.0)
            {
                CFNumberRef number = CFNumberCreate(nullptr, kCFNumberDoubleType, &kern);
                CFAttributedStringSetAttribute(attributed_, CFRangeMake(u16Of_[k], u16Of_[k + 1] - u16Of_[k]),
                                               kCTKernAttributeName, number);
                CFRelease(number);
            }
        }
        CFAttributedStringEndEditing(attributed_);
        typesetter_ = CTTypesetterCreateWithAttributedString(attributed_);
        stringDirty_ = false;
        linesDirty_ = true;
    }

    // ---- 断行与行度量 ------------------------------------------------------------------------
    UINT32 CpAt(CFIndex u16) const
    {
        if (u16 <= 0)
            return 0;
        if (static_cast<size_t>(u16) >= cpAtU16_.size())
            return static_cast<UINT32>(text_.size());
        return cpAtU16_[static_cast<size_t>(u16)];
    }

    CTLineRef CreateLine(UINT32 start, UINT32 end) const
    {
        if (end <= start)
            return nullptr;
        return CTTypesetterCreateLine(typesetter_, CFRangeMake(u16Of_[start], u16Of_[end] - u16Of_[start]));
    }

    void NaturalMetrics(const Line &line, double &ascent, double &descent, double &gap)
    {
        ascent = descent = gap = 0.0;
        bool any = false;
        if (line.line)
        {
            CFArrayRef runs = CTLineGetGlyphRuns(line.line);
            for (CFIndex r = 0; r < CFArrayGetCount(runs); ++r)
            {
                auto run = static_cast<CTRunRef>(CFArrayGetValueAtIndex(runs, r));
                CFDictionaryRef attributes = CTRunGetAttributes(run);
                double a = 0, d = 0, g = 0;
                if (CFDictionaryContainsKey(attributes, kCTRunDelegateAttributeName))
                {
                    CGFloat ra = 0, rd = 0;
                    CTRunGetTypographicBounds(run, CFRangeMake(0, 0), &ra, &rd, nullptr);
                    a = ra;
                    d = rd;
                }
                else
                {
                    // 行高和基线按这一行的请求字体算，不按 CoreText 实际挑中的回退字体。
                    // 例如数学字母 𝕏 会回落到 STIXTwoMath：它的 ascent 更小且 leading 为 4，
                    // 若用它的度量，居中后会比同排的普通字符/箭头明显偏上。
                    CTFontRef font = nullptr;
                    const CFRange runRange = CTRunGetStringRange(run);
                    const UINT32 cp = CpAt(runRange.location);
                    if (cp < attrs_.size() && attrs_[cp].inlineObject < 0)
                        font = FontFor(attrs_[cp]);
                    else
                        font = FormatPrimaryFont(props);
                    if (!font)
                        continue;
                    a = CTFontGetAscent(font);
                    d = CTFontGetDescent(font);
                    g = CTFontGetLeading(font);
                }
                ascent = std::max(ascent, a);
                descent = std::max(descent, d);
                gap = std::max(gap, g);
                any = true;
            }
        }
        if (!any)
        {
            const UINT32 n = static_cast<UINT32>(text_.size());
            CTFontRef font = nullptr;
            if (n == 0)
                font = FormatPrimaryFont(props);
            else
            {
                const UINT32 at = line.cpStart < n ? line.cpStart : n - 1;
                font = FontFor(attrs_[at]);
            }
            ascent = CTFontGetAscent(font);
            descent = CTFontGetDescent(font);
            gap = CTFontGetLeading(font);
        }
    }

    void MeasureWidths(Line &line)
    {
        if (!line.line)
        {
            line.width = line.widthWithWhitespace = 0.0;
            return;
        }
        line.widthWithWhitespace = CTLineGetTypographicBounds(line.line, nullptr, nullptr, nullptr);
        line.width = std::max(0.0, line.widthWithWhitespace - CTLineGetTrailingWhitespaceWidth(line.line));
    }

    // 省略：把 [line.cpStart, line.contentEnd) 截到 budget 宽并接上省略号。forceSign 表示后面还有被隐藏的文字。
    void TrimLine(Line &line, double maxWidth, bool forceSign)
    {
        const bool hasSign = props.trimmingSign != nullptr;
        double signWidth = 0.0;
        if (hasSign)
        {
            CORETEXT_INLINE_OBJECT_METRICS m = {};
            props.trimmingSign->GetMetrics(&m);
            signWidth = m.width;
        }
        if (!forceSign && line.width <= maxWidth + 0.001)
            return;
        const double budget = std::max(0.0, maxWidth - signWidth);
        UINT32 cut = line.contentEnd;
        if (line.line && line.width > budget + 0.001)
        {
            CFIndex ctIndex = CTLineGetStringIndexForPosition(line.line, CGPointMake(budget, 0.0));
            cut = ctIndex == kCFNotFound ? line.cpStart : CpAt(ctIndex + line.indexOffset);
            cut = std::clamp(cut, line.cpStart, line.contentEnd);
            while (cut > line.cpStart && Offset(line, cut) > budget + 0.001)
            {
                UINT32 s = cut, e = cut;
                ClusterBefore(cut, s, e);
                cut = s;
            }
            if (props.trimming.granularity == CORETEXT_TRIMMING_GRANULARITY_WORD)
            {
                UINT32 word = cut;
                while (word > line.cpStart && !IsWhitespace(text_[word - 1]) && !IsWideBreakable(text_[word - 1]))
                    --word;
                if (word > line.cpStart)
                    cut = word;
            }
        }
        // 截断处前面的空白不保留
        while (cut > line.cpStart && IsWhitespace(text_[cut - 1]))
            --cut;
        CFAttributedStringRef sub = CFAttributedStringCreateWithSubstring(
            nullptr, attributed_, CFRangeMake(u16Of_[line.cpStart], u16Of_[cut] - u16Of_[line.cpStart]));
        CFMutableAttributedStringRef display = CFAttributedStringCreateMutableCopy(nullptr, 0, sub);
        CFRelease(sub);
        if (hasSign)
        {
            const UINT32 n = static_cast<UINT32>(text_.size());
            UINT32 attrAt = cut > line.cpStart ? cut - 1 : std::min(line.cpStart, n ? n - 1 : 0);
            CFMutableDictionaryRef attributes = nullptr;
            if (n > 0)
            {
                CFDictionaryRef source = CFAttributedStringGetAttributes(attributed_, u16Of_[attrAt], nullptr);
                attributes = CFDictionaryCreateMutableCopy(nullptr, 0, source);
            }
            else
            {
                attributes = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                                                       &kCFTypeDictionaryValueCallBacks);
            }
            if (CFDictionaryContainsKey(attributes, kCTRunDelegateAttributeName) || !CFDictionaryContainsKey(attributes, kCTFontAttributeName))
            {
                CFDictionarySetValue(attributes, kCTFontAttributeName,
                                     n > 0 ? FontFor(attrs_[attrAt]) : FormatPrimaryFont(props));
            }
            CFDictionaryRemoveValue(attributes, kCTRunDelegateAttributeName);
            CFDictionaryRemoveValue(attributes, IconKey());
            CFDictionaryRemoveValue(attributes, InlineKey());
            CFDictionaryRemoveValue(attributes, kCTKernAttributeName);
            CFDictionaryRemoveValue(attributes, UnderlineKey());
            CFDictionarySetValue(attributes, kCTForegroundColorFromContextAttributeName, kCFBooleanTrue);
            const CFIndex at = CFAttributedStringGetLength(display);
            CFAttributedStringReplaceString(display, CFRangeMake(at, 0), CFSTR("…"));
            CFAttributedStringSetAttributes(display, CFRangeMake(at, 1), attributes, true);
            CFRelease(attributes);
        }
        if (line.line)
            CFRelease(line.line);
        line.line = CFAttributedStringGetLength(display) > 0 ? CTLineCreateWithAttributedString(display) : nullptr;
        CFRelease(display);
        line.indexOffset = u16Of_[line.cpStart];
        line.contentEnd = cut;
        line.trailingWhitespace = 0;
        line.trimmed = true;
        MeasureWidths(line);
    }

    void BuildLines()
    {
        ReleaseLines();
        const UINT32 n = static_cast<UINT32>(text_.size());
        const bool wrap = props.wordWrapping != CORETEXT_WORD_WRAPPING_NO_WRAP;
        const double maxWidth = Finite(maxWidth_);
        const double wrapWidth = wrap ? std::max(maxWidth, 0.0) : kUnbounded;

        UINT32 pos = 0;
        while (true)
        {
            UINT32 paraEnd = pos;
            while (paraEnd < n && !IsNewline(text_[paraEnd]))
                ++paraEnd;
            UINT32 newline = 0;
            if (paraEnd < n)
                newline = (text_[paraEnd] == L'\r' && paraEnd + 1 < n && text_[paraEnd + 1] == L'\n') ? 2 : 1;

            UINT32 lineStart = pos;
            do
            {
                Line line;
                line.cpStart = lineStart;
                UINT32 lineEnd = paraEnd;
                if (lineStart < paraEnd && wrap)
                {
                    const CFIndex start = u16Of_[lineStart];
                    const CFIndex avail = u16Of_[paraEnd] - start;
                    CFIndex count = props.wordWrapping == CORETEXT_WORD_WRAPPING_CHARACTER
                                        ? CTTypesetterSuggestClusterBreak(typesetter_, start, wrapWidth)
                                        : CTTypesetterSuggestLineBreak(typesetter_, start, wrapWidth);
                    count = std::clamp<CFIndex>(count, 1, avail);
                    lineEnd = CpAt(start + count);
                    if (lineEnd <= lineStart)
                        lineEnd = lineStart + 1;
                    if (u16Of_[lineEnd] != start + count && lineEnd < paraEnd && CpAt(start + count) == lineEnd)
                        ++lineEnd;
                    lineEnd = std::min(lineEnd, paraEnd);
                }
                line.contentEnd = lineEnd;
                line.line = CreateLine(lineStart, lineEnd);
                UINT32 ws = lineEnd;
                while (ws > lineStart && IsWhitespace(text_[ws - 1]))
                    --ws;
                line.trailingWhitespace = lineEnd - ws;
                line.cpLength = lineEnd - lineStart;
                if (lineEnd == paraEnd)
                {
                    line.newlineLength = newline;
                    line.cpLength += newline;
                }
                MeasureWidths(line);
                lines_.push_back(line);
                lineStart = lineEnd;
            } while (lineStart < paraEnd);

            if (paraEnd >= n)
                break;
            pos = paraEnd + newline;
            if (pos >= n)
            {
                // 结尾的换行开出一个空行
                Line empty;
                empty.cpStart = n;
                empty.contentEnd = n;
                lines_.push_back(empty);
                break;
            }
        }

        // 行高与基线
        for (Line &line : lines_)
        {
            double ascent = 0, descent = 0, gap = 0;
            NaturalMetrics(line, ascent, descent, gap);
            switch (props.lineSpacingMethod)
            {
            case CORETEXT_LINE_SPACING_METHOD_UNIFORM:
                line.height = props.lineSpacing;
                line.baseline = props.baseline;
                break;
            case CORETEXT_LINE_SPACING_METHOD_PROPORTIONAL:
                line.height = (ascent + descent + gap) * props.lineSpacing;
                line.baseline = ascent * props.baseline;
                break;
            default:
                line.height = ascent + descent + gap;
                line.baseline = ascent;
                break;
            }
        }

        // 省略
        if (props.trimming.granularity != CORETEXT_TRIMMING_GRANULARITY_NONE)
        {
            const double maxHeight = Finite(maxHeight_);
            double total = 0.0;
            for (const Line &line : lines_)
                total += line.height;
            if (lines_.size() > 1 && total > maxHeight + 0.001)
            {
                size_t keep = 0;
                double bottom = 0.0;
                for (const Line &line : lines_)
                {
                    if (bottom + line.height > maxHeight + 0.001)
                        break;
                    bottom += line.height;
                    ++keep;
                }
                keep = std::max<size_t>(keep, 1);
                if (keep < lines_.size())
                {
                    Line &last = lines_[keep - 1];
                    // 最后一行接上它所在段落剩下的内容，再截断
                    UINT32 paraEnd = last.cpStart;
                    while (paraEnd < n && !IsNewline(text_[paraEnd]))
                        ++paraEnd;
                    if (paraEnd > last.contentEnd)
                    {
                        if (last.line)
                            CFRelease(last.line);
                        last.contentEnd = paraEnd;
                        last.line = CreateLine(last.cpStart, paraEnd);
                        last.indexOffset = 0;
                        MeasureWidths(last);
                    }
                    for (size_t k = keep; k < lines_.size(); ++k)
                        if (lines_[k].line)
                            CFRelease(lines_[k].line);
                    lines_.resize(keep);
                    last.cpLength = n - last.cpStart;
                    last.newlineLength = 0;
                    TrimLine(last, maxWidth, true);
                }
            }
            for (Line &line : lines_)
                if (!line.trimmed && line.width > maxWidth + 0.001)
                    TrimLine(line, maxWidth, false);
        }

        contentHeight_ = 0.0;
        for (Line &line : lines_)
        {
            line.top = contentHeight_;
            contentHeight_ += line.height;
            switch (props.textAlignment)
            {
            case CORETEXT_TEXT_ALIGNMENT_TRAILING:
                line.x = maxWidth - line.width;
                break;
            case CORETEXT_TEXT_ALIGNMENT_CENTER:
                line.x = (maxWidth - line.width) * 0.5;
                break;
            default:
                line.x = 0.0;
                break;
            }
        }
        const double maxHeight = Finite(maxHeight_);
        switch (props.paragraphAlignment)
        {
        case CORETEXT_PARAGRAPH_ALIGNMENT_FAR:
            yOffset_ = maxHeight - contentHeight_;
            break;
        case CORETEXT_PARAGRAPH_ALIGNMENT_CENTER:
            yOffset_ = (maxHeight - contentHeight_) * 0.5;
            break;
        default:
            yOffset_ = 0.0;
            break;
        }
        linesDirty_ = false;
    }

    void Build()
    {
        if (stringDirty_ || !attributed_)
            BuildString();
        if (linesDirty_)
            BuildLines();
    }

    // ---- 命中测试辅助 ------------------------------------------------------------------------
    const Line &LineFor(UINT32 pos) const
    {
        for (const Line &line : lines_)
            if (pos < line.cpStart + line.cpLength)
                return line;
        return lines_.back();
    }

    // 行内码点 pos 处的 x（相对行原点）
    double Offset(const Line &line, UINT32 pos) const
    {
        if (!line.line)
            return 0.0;
        pos = std::clamp(pos, line.cpStart, line.contentEnd);
        const CFIndex index = u16Of_[pos] - line.indexOffset;
        return CTLineGetOffsetForStringIndex(line.line, index, nullptr);
    }

    void ClusterAt(UINT32 pos, UINT32 &start, UINT32 &end) const
    {
        const UINT32 n = static_cast<UINT32>(text_.size());
        if (pos >= n)
        {
            start = end = n;
            return;
        }
        const CFRange range = CFStringGetRangeOfComposedCharactersAtIndex(string_.get(), u16Of_[pos]);
        start = CpAt(range.location);
        end = CpAt(range.location + range.length);
        if (end <= start)
            end = start + 1;
    }

    void ClusterBefore(UINT32 pos, UINT32 &start, UINT32 &end) const
    {
        if (pos == 0)
        {
            start = end = 0;
            return;
        }
        const CFRange range = CFStringGetRangeOfComposedCharactersAtIndex(string_.get(), u16Of_[pos] - 1);
        start = CpAt(range.location);
        end = CpAt(range.location + range.length);
        if (end <= start)
            end = start + 1;
    }

    void FillHitMetrics(const Line &line, UINT32 start, UINT32 end, CORETEXT_HIT_TEST_METRICS *metrics) const
    {
        const double left = Offset(line, std::min(start, line.contentEnd));
        const double right = Offset(line, std::min(end, line.contentEnd));
        metrics->textPosition = start;
        metrics->length = end - start;
        metrics->left = static_cast<FLOAT>(line.x + std::min(left, right));
        metrics->top = static_cast<FLOAT>(yOffset_ + line.top);
        metrics->width = static_cast<FLOAT>(std::fabs(right - left));
        metrics->height = static_cast<FLOAT>(line.height);
        metrics->bidiLevel = 0;
        const bool object = start < text_.size() && attrs_[start].inlineObject >= 0;
        metrics->isText = object ? FALSE : TRUE;
        metrics->isTrimmed = line.trimmed && start >= line.contentEnd ? TRUE : FALSE;
    }

    void CollectClusters(std::vector<CORETEXT_CLUSTER_METRICS> &clusters) const
    {
        const UINT32 n = static_cast<UINT32>(text_.size());
        for (const Line &line : lines_)
        {
            UINT32 pos = line.cpStart;
            const UINT32 lineEnd = std::min(line.cpStart + line.cpLength, n);
            while (pos < lineEnd)
            {
                CORETEXT_CLUSTER_METRICS m = {};
                UINT32 start = pos, end = pos + 1;
                if (pos < line.contentEnd)
                {
                    ClusterAt(pos, start, end);
                    end = std::min(end, line.contentEnd);
                    m.width = static_cast<FLOAT>(Offset(line, end) - Offset(line, start));
                }
                else if (text_[pos] == L'\r' && pos + 1 < lineEnd && text_[pos + 1] == L'\n')
                {
                    end = pos + 2;
                }
                const wchar_t c = text_[start];
                m.length = static_cast<UINT16>(end - start);
                m.isNewline = IsNewline(c) ? 1 : 0;
                m.isWhitespace = (IsWhitespace(c) || IsNewline(c)) ? 1 : 0;
                const bool nextWide = end < n && IsWideBreakable(text_[end]);
                m.canWrapLineAfter = (m.isWhitespace || IsWideBreakable(c) || nextWide || end >= n) ? 1 : 0;
                clusters.push_back(m);
                pos = end;
            }
        }
    }

    // ---- 绘制辅助 ----------------------------------------------------------------------------
    QUARTZ_COLOR_F RunColor(CFDictionaryRef attributes, const TextDrawOptions &options) const
    {
        auto number = static_cast<CFNumberRef>(CFDictionaryGetValue(attributes, EffectKey()));
        if (number)
        {
            int index = -1;
            CFNumberGetValue(number, kCFNumberIntType, &index);
            QUARTZ_COLOR_F color = {};
            if (index >= 0 && static_cast<size_t>(index) < effects_.size() &&
                BrushSolidColor(effects_[static_cast<size_t>(index)].Get(), &color))
                return color;
        }
        return options.defaultColor;
    }

    void DrawRun(CGContextRef context, CTRunRef run, const TextDrawOptions &options, double deviceScale) const
    {
        CFDictionaryRef attributes = CTRunGetAttributes(run);
        if (CFDictionaryContainsKey(attributes, InlineKey()))
            return; // 内联对象没有渲染器可调用，只占位
        const QUARTZ_COLOR_F color = RunColor(attributes, options);
        const CGFloat components[4] = {color.r, color.g, color.b, color.a};
        CGContextSetFillColor(context, components);
        const CFIndex glyphCount = CTRunGetGlyphCount(run);
        if (glyphCount <= 0)
            return;
        std::vector<CGPoint> positions(static_cast<size_t>(glyphCount));
        CTRunGetPositions(run, CFRangeMake(0, 0), positions.data());

        if (auto iconNumber = static_cast<CFNumberRef>(CFDictionaryGetValue(attributes, IconKey())))
        {
            int codepoint = 0;
            double em = 0.0;
            CFNumberGetValue(iconNumber, kCFNumberIntType, &codepoint);
            if (auto sizeNumber = static_cast<CFNumberRef>(CFDictionaryGetValue(attributes, IconSizeKey())))
                CFNumberGetValue(sizeNumber, kCFNumberDoubleType, &em);
            const int emPixels = static_cast<int>(std::lround(em * deviceScale));
            CGImageRef mask = IconMask(static_cast<UINT32>(codepoint), std::max(emPixels, 1));
            if (!mask)
                return;
            for (const CGPoint &position : positions)
            {
                const CGRect box = CGRectMake(position.x, -em * kIconDescentEm, em, em);
                CGContextSaveGState(context);
                CGContextClipToMask(context, box, mask);
                CGContextFillRect(context, box);
                CGContextRestoreGState(context);
            }
            return;
        }

        CGContextSetTextPosition(context, 0.0, 0.0);
        CTRunDraw(run, context, CFRangeMake(0, 0));

        const bool underline = CFDictionaryContainsKey(attributes, UnderlineKey());
        const bool strike = CFDictionaryContainsKey(attributes, StrikeKey());
        if (underline || strike)
        {
            auto font = static_cast<CTFontRef>(CFDictionaryGetValue(attributes, kCTFontAttributeName));
            const double width = CTRunGetTypographicBounds(run, CFRangeMake(0, 0), nullptr, nullptr, nullptr);
            const double x = positions.front().x;
            const double thickness = font ? std::max<double>(CTFontGetUnderlineThickness(font), 0.5) : 1.0;
            if (underline)
            {
                const double y = font ? CTFontGetUnderlinePosition(font) : -1.0;
                CGContextFillRect(context, CGRectMake(x, y - thickness * 0.5, width, thickness));
            }
            if (strike)
            {
                const double y = font ? CTFontGetXHeight(font) * 0.5 : 4.0;
                CGContextFillRect(context, CGRectMake(x, y - thickness * 0.5, width, thickness));
            }
        }
    }

    struct CFDeleter
    {
        void operator()(CFStringRef ref) const
        {
            if (ref)
                CFRelease(ref);
        }
    };

    std::wstring text_;
    FLOAT maxWidth_;
    FLOAT maxHeight_;
    std::vector<CharAttr> attrs_;
    std::vector<std::wstring> families_;
    std::vector<ResolvedFamily> resolved_;
    std::vector<std::wstring> locales_;
    std::vector<AppleRef<IUnknown>> effects_;
    std::vector<AppleRef<CoreTextInlineObject>> inlineObjects_;
    std::vector<AppleRef<CoreTextTypography>> typographies_;

    bool stringDirty_ = true;
    bool linesDirty_ = true;
    std::unique_ptr<const __CFString, CFDeleter> string_;
    CFMutableAttributedStringRef attributed_ = nullptr;
    CTTypesetterRef typesetter_ = nullptr;
    std::vector<CFIndex> u16Of_;
    std::vector<UINT32> cpAtU16_;
    std::vector<std::unique_ptr<DelegateInfo>> delegateInfo_;
    std::vector<CTRunDelegateRef> delegates_;
    std::vector<Line> lines_;
    double contentHeight_ = 0.0;
    double yOffset_ = 0.0;
};

const FormatProps *PropsOf(CoreTextFormat *format)
{
    if (!format)
        return nullptr;
    if (auto *own = dynamic_cast<TextFormat *>(format))
        return &own->props;
    if (auto *layout = dynamic_cast<TextLayout *>(format))
        return &layout->Props();
    return nullptr;
}

HRESULT CreateTextLayout(const WCHAR *string, UINT32 length, CoreTextFormat *format, FLOAT maxWidth,
                         FLOAT maxHeight, CoreTextLayout **layout)
{
    if (!layout)
        return E_INVALIDARG;
    *layout = nullptr;
    const FormatProps *props = PropsOf(format);
    if (!props || (!string && length > 0) || !(maxWidth >= 0.0f) || !(maxHeight >= 0.0f))
        return E_INVALIDARG;
    return msimeui::apple::com::Hand<CoreTextLayout>(new TextLayout(*props, string, length, maxWidth, maxHeight), layout);
}
} // namespace msimeui::apple::coretext

namespace msimeui::apple
{
void DrawTextLayout(CoreTextLayout *layout, CGContextRef context, FLOAT originX, FLOAT originY,
                    const TextDrawOptions &options)
{
    if (auto *own = dynamic_cast<coretext::TextLayout *>(layout))
        own->Render(context, originX, originY, options);
}
} // namespace msimeui::apple
