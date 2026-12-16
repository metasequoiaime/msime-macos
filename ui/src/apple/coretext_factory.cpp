// CoreText 工厂：文本格式、布局、省略号、回退构建器。
#include "coretext_internal.h"

namespace msimeui::apple::coretext
{
namespace
{
class Typography final : public msimeui::apple::com::ComObject<CoreTextTypography>
{
};

class FallbackBuilder final : public msimeui::apple::com::ComObject<CoreTextFontFallbackBuilder>
{
  public:
    HRESULT STDMETHODCALLTYPE AddMapping(const CORETEXT_UNICODE_RANGE *ranges, UINT32 rangesCount,
                                         const WCHAR **targetFamilyNames, UINT32 targetFamilyNamesCount,
                                         CoreTextFontCollection *, const WCHAR *, const WCHAR *, FLOAT) override
    {
        if ((!ranges && rangesCount) || (!targetFamilyNames && targetFamilyNamesCount))
            return E_INVALIDARG;
        FallbackMapping mapping;
        mapping.ranges.assign(ranges, ranges + rangesCount);
        for (UINT32 i = 0; i < targetFamilyNamesCount; ++i)
            if (targetFamilyNames[i])
                mapping.families.emplace_back(targetFamilyNames[i]);
        mappings_.push_back(std::move(mapping));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE AddMappings(CoreTextFontFallback *fontFallback) override
    {
        auto *fallback = dynamic_cast<FontFallback *>(fontFallback);
        if (!fallback)
            return E_INVALIDARG;
        mappings_.insert(mappings_.end(), fallback->mappings.begin(), fallback->mappings.end());
        includesSystem_ = includesSystem_ || fallback->includesSystem;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateFontFallback(CoreTextFontFallback **fontFallback) override
    {
        auto *fallback = new FontFallback();
        fallback->mappings = mappings_;
        fallback->includesSystem = includesSystem_;
        return msimeui::apple::com::Hand<CoreTextFontFallback>(fallback, fontFallback);
    }

  private:
    std::vector<FallbackMapping> mappings_;
    bool includesSystem_ = false;
};

class Factory final : public msimeui::apple::com::ComObject<CoreTextFactory2>
{
  public:
    HRESULT STDMETHODCALLTYPE GetSystemFontCollection(CoreTextFontCollection **fontCollection, BOOL) override
    {
        return CreateSystemFontCollection(fontCollection);
    }
    HRESULT STDMETHODCALLTYPE CreateTextFormat(const WCHAR *fontFamilyName, CoreTextFontCollection *fontCollection,
                                               CORETEXT_FONT_WEIGHT fontWeight, CORETEXT_FONT_STYLE fontStyle,
                                               CORETEXT_FONT_STRETCH fontStretch, FLOAT fontSize,
                                               const WCHAR *localeName, CoreTextFormat **textFormat) override
    {
        if (!textFormat)
            return E_INVALIDARG;
        *textFormat = nullptr;
        if (!fontFamilyName || !(fontSize > 0.0f) || fontWeight < 1 || fontWeight > 999)
            return E_INVALIDARG;
        auto *format = new TextFormat();
        format->props.family = fontFamilyName;
        format->props.collection = fontCollection;
        format->props.weight = fontWeight;
        format->props.style = fontStyle;
        format->props.stretch = fontStretch;
        format->props.size = fontSize;
        format->props.locale = localeName ? localeName : L"";
        return msimeui::apple::com::Hand<CoreTextFormat>(format, textFormat);
    }
    HRESULT STDMETHODCALLTYPE CreateTypography(CoreTextTypography **typography) override
    {
        return msimeui::apple::com::Hand<CoreTextTypography>(new Typography(), typography);
    }
    HRESULT STDMETHODCALLTYPE CreateTextLayout(const WCHAR *string, UINT32 stringLength,
                                               CoreTextFormat *textFormat, FLOAT maxWidth, FLOAT maxHeight,
                                               CoreTextLayout **textLayout) override
    {
        return coretext::CreateTextLayout(string, stringLength, textFormat, maxWidth, maxHeight, textLayout);
    }
    HRESULT STDMETHODCALLTYPE CreateGdiCompatibleTextLayout(const WCHAR *string, UINT32 stringLength,
                                                            CoreTextFormat *textFormat, FLOAT layoutWidth,
                                                            FLOAT layoutHeight, FLOAT, const CORETEXT_MATRIX *, BOOL,
                                                            CoreTextLayout **textLayout) override
    {
        return coretext::CreateTextLayout(string, stringLength, textFormat, layoutWidth, layoutHeight, textLayout);
    }
    HRESULT STDMETHODCALLTYPE CreateEllipsisTrimmingSign(CoreTextFormat *textFormat,
                                                         CoreTextInlineObject **trimmingSign) override
    {
        const FormatProps *props = PropsOf(textFormat);
        if (!props || !trimmingSign)
            return E_INVALIDARG;
        return msimeui::apple::com::Hand<CoreTextInlineObject>(new EllipsisSign(*props), trimmingSign);
    }
    HRESULT STDMETHODCALLTYPE GetSystemFontFallback(CoreTextFontFallback **fontFallback) override
    {
        if (!fontFallback)
            return E_INVALIDARG;
        static FontFallback *system = [] {
            auto *fallback = new FontFallback();
            fallback->includesSystem = true;
            return fallback;
        }();
        system->AddRef();
        *fontFallback = system;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateFontFallbackBuilder(CoreTextFontFallbackBuilder **fontFallbackBuilder) override
    {
        return msimeui::apple::com::Hand<CoreTextFontFallbackBuilder>(new FallbackBuilder(), fontFallbackBuilder);
    }
};
} // namespace

EllipsisSign::EllipsisSign(const FormatProps &props)
{
    CTFontRef font = FormatPrimaryFont(props);
    UniChar ellipsis = 0x2026;
    CGGlyph glyph = 0;
    CGSize advance = {};
    if (CTFontGetGlyphsForCharacters(font, &ellipsis, &glyph, 1))
        CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &glyph, &advance, 1);
    else
        advance.width = props.size;
    metrics_.width = static_cast<FLOAT>(advance.width);
    metrics_.height = static_cast<FLOAT>(CTFontGetAscent(font) + CTFontGetDescent(font));
    metrics_.baseline = static_cast<FLOAT>(CTFontGetAscent(font));
    metrics_.supportsSideways = FALSE;
}

HRESULT STDMETHODCALLTYPE EllipsisSign::GetMetrics(CORETEXT_INLINE_OBJECT_METRICS *metrics)
{
    if (!metrics)
        return E_INVALIDARG;
    *metrics = metrics_;
    return S_OK;
}
} // namespace msimeui::apple::coretext

namespace msimeui::apple
{
CoreTextFactory *SharedCoreTextFactory()
{
    static CoreTextFactory *factory = new coretext::Factory();
    return factory;
}
} // namespace msimeui::apple

HRESULT CoreTextCreateFactory(CORETEXT_FACTORY_TYPE factoryType, REFIID iid, IUnknown **factory)
{
    if (!factory)
        return E_INVALIDARG;
    *factory = nullptr;
    if (factoryType == CORETEXT_FACTORY_TYPE_SHARED)
    {
        return msimeui::apple::SharedCoreTextFactory()->QueryInterface(iid, reinterpret_cast<void **>(factory));
    }
    auto *created = new msimeui::apple::coretext::Factory();
    const HRESULT hr = created->QueryInterface(iid, reinterpret_cast<void **>(factory));
    created->Release();
    return hr;
}
