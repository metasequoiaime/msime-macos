#include "msimeui/Fonts.h"

#include "msimeui/apple/CoreTextLayout.h"
#include <atomic>
#include <map>
#include <mutex>
#include <utility>
#include <vector>
#include "msimeui/apple/AppleRef.h"

namespace msimeui
{
using msimeui::apple::AppleRef;

namespace
{
bool FontFamilyExists(CoreTextFactory *factory, const wchar_t *name)
{
    if (!factory || !name)
    {
        return false;
    }
    AppleRef<CoreTextFontCollection> fonts;
    if (FAILED(factory->GetSystemFontCollection(fonts.GetAddressOf())) || !fonts)
    {
        return false;
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    return SUCCEEDED(fonts->FindFamilyName(name, &index, &exists)) && exists;
}

CoreTextFactory *SharedFactory()
{
    // Called from several window threads, so the lazy creation needs a lock of
    // its own; the factory is never reset, so the returned pointer stays valid.
    static std::mutex mutex;
    static AppleRef<CoreTextFactory> factory;
    std::lock_guard<std::mutex> lock(mutex);
    if (!factory)
    {
        CoreTextCreateFactory(CORETEXT_FACTORY_TYPE_SHARED, __uuidof(CoreTextFactory),
                            reinterpret_cast<IUnknown **>(factory.GetAddressOf()));
    }
    return factory.Get();
}

constexpr wchar_t kFluentIconsFamily[] = L"Segoe Fluent Icons";
constexpr wchar_t kMdl2IconsFamily[] = L"Segoe MDL2 Assets";

AppleRef<CoreTextFont> FindFont(CoreTextFactory *factory, const wchar_t *name)
{
    if (!factory || !name)
    {
        return nullptr;
    }
    AppleRef<CoreTextFontCollection> fonts;
    if (FAILED(factory->GetSystemFontCollection(fonts.GetAddressOf())) || !fonts)
    {
        return nullptr;
    }
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (FAILED(fonts->FindFamilyName(name, &index, &exists)) || !exists)
    {
        return nullptr;
    }
    AppleRef<CoreTextFontFamily> family;
    if (FAILED(fonts->GetFontFamily(index, family.GetAddressOf())))
    {
        return nullptr;
    }
    AppleRef<CoreTextFont> font;
    if (FAILED(family->GetFirstMatchingFont(CORETEXT_FONT_WEIGHT_NORMAL, CORETEXT_FONT_STRETCH_NORMAL,
                                            CORETEXT_FONT_STYLE_NORMAL, font.GetAddressOf())))
    {
        return nullptr;
    }
    return font;
}

struct IconFontEntry
{
    const wchar_t *family = nullptr;
    bool isMdl2 = false;
    AppleRef<CoreTextFont> font;
};

// Installed icon fonts, in preference order. Kept once the probe finds one, so
// a font installed while the process runs is only picked up after a restart. An
// empty result is not kept: a transient CoreText failure on the first call
// would otherwise degrade every icon to its text label for the whole process.
// Callers must hold the ResolveIconGlyph mutex, its only caller.
const std::vector<IconFontEntry> &IconFonts()
{
    static std::vector<IconFontEntry> entries;
    if (!entries.empty())
    {
        return entries;
    }
    CoreTextFactory *factory = SharedFactory();
    if (AppleRef<CoreTextFont> fluent = FindFont(factory, kFluentIconsFamily))
    {
        entries.push_back({kFluentIconsFamily, false, std::move(fluent)});
    }
    if (AppleRef<CoreTextFont> mdl2 = FindFont(factory, kMdl2IconsFamily))
    {
        entries.push_back({kMdl2IconsFamily, true, std::move(mdl2)});
    }
    return entries;
}

bool FontHasCodepoint(CoreTextFont *font, wchar_t codepoint)
{
    if (!font || codepoint == 0)
    {
        return false;
    }
    BOOL exists = FALSE;
    return SUCCEEDED(font->HasCharacter(codepoint, &exists)) && exists;
}
} // namespace

const wchar_t *UiFontFallbackFamily()
{
    return L"Microsoft YaHei";
}

const wchar_t *UiFontFamily()
{
    CoreTextFactory *factory = SharedFactory();
    static const wchar_t *family =
        FontFamilyExists(factory, L"Noto Sans SC") ? L"Noto Sans SC" : UiFontFallbackFamily();
    return family;
}

IconGlyph ResolveIconGlyph(wchar_t fluentCodepoint, wchar_t mdl2Codepoint)
{
    static std::mutex mutex;
    static std::map<std::pair<wchar_t, wchar_t>, IconGlyph> cache;

    const std::pair<wchar_t, wchar_t> key{fluentCodepoint, mdl2Codepoint};
    std::lock_guard<std::mutex> lock(mutex);
    const auto cached = cache.find(key);
    if (cached != cache.end())
    {
        return cached->second;
    }

    IconGlyph resolved;
    const std::vector<IconFontEntry> &fonts = IconFonts();
    if (fonts.empty())
    {
        // No icon font found yet. Report the text fallback but do not cache it,
        // so a later call can still pick one up once CoreText recovers.
        return resolved;
    }
    for (const IconFontEntry &entry : fonts)
    {
        const wchar_t codepoint = (entry.isMdl2 && mdl2Codepoint != 0) ? mdl2Codepoint : fluentCodepoint;
        if (FontHasCodepoint(entry.font.Get(), codepoint))
        {
            resolved.family = entry.family;
            resolved.codepoint = codepoint;
            break;
        }
    }
    cache.emplace(key, resolved);
    return resolved;
}

void ApplyUiFontFallback(CoreTextFactory *factory, CoreTextFormat *format)
{
    if (!factory || !format)
    {
        return;
    }
    AppleRef<CoreTextFactory2> factory2;
    if (FAILED(factory->QueryInterface(IID_PPV_ARGS(&factory2))))
    {
        return;
    }

    static AppleRef<CoreTextFontFallback> cachedFallback;
    static CoreTextFactory *cachedFactory = nullptr;
    if (!cachedFallback || cachedFactory != factory)
    {
        AppleRef<CoreTextFontFallbackBuilder> builder;
        if (FAILED(factory2->CreateFontFallbackBuilder(builder.GetAddressOf())))
        {
            return;
        }

        // Only CJK: mapping all of Unicode to Noto/YaHei replaces system fallback
        // and makes Segoe UI Emoji (COLR) tofu.
        static const CORETEXT_UNICODE_RANGE kCjk[] = {
            {0x2E80, 0x2EFF},   {0x2F00, 0x2FDF},   {0x3000, 0x303F},   {0x3040, 0x30FF},   {0x3100, 0x312F},
            {0x31A0, 0x31BF},   {0x31C0, 0x31EF},   {0x3200, 0x32FF},   {0x3300, 0x33FF},   {0x3400, 0x4DBF},
            {0x4E00, 0x9FFF},   {0xF900, 0xFAFF},   {0xFF00, 0xFFEF},   {0x20000, 0x2A6DF}, {0x2A700, 0x2B73F},
            {0x2B740, 0x2B81F}, {0x2B820, 0x2CEAF}, {0x2CEB0, 0x2EBEF}, {0x30000, 0x3134F},
        };
        WCHAR const *cjkFamilies[] = {L"Noto Sans SC", UiFontFallbackFamily()};
        if (FAILED(builder->AddMapping(kCjk, static_cast<UINT32>(sizeof(kCjk) / sizeof(kCjk[0])), cjkFamilies, 2,
                                       nullptr, nullptr, nullptr, 1.0f)))
        {
            return;
        }

        if (FontFamilyExists(factory, L"Segoe UI Emoji"))
        {
            static const CORETEXT_UNICODE_RANGE kEmoji[] = {
                {0x200D, 0x200D},   {0x2600, 0x27BF},   {0xFE00, 0xFE0F},   {0x1F000, 0x1F02F},
                {0x1F0A0, 0x1F0FF}, {0x1F300, 0x1FAFF}, {0x1F1E6, 0x1F1FF},
            };
            WCHAR const *emojiFamilies[] = {L"Segoe UI Emoji"};
            builder->AddMapping(kEmoji, static_cast<UINT32>(sizeof(kEmoji) / sizeof(kEmoji[0])), emojiFamilies, 1,
                                nullptr, nullptr, nullptr, 1.0f);
        }

        // Everything else keeps the system fallback; without it a symbol the primary
        // font lacks (arrows, math, Hangul, ...) had no fallback at all and drew tofu.
        AppleRef<CoreTextFontFallback> systemFallback;
        if (SUCCEEDED(factory2->GetSystemFontFallback(systemFallback.GetAddressOf())))
        {
            builder->AddMappings(systemFallback.Get());
        }

        AppleRef<CoreTextFontFallback> customFallback;
        if (FAILED(builder->CreateFontFallback(customFallback.GetAddressOf())))
        {
            return;
        }
        cachedFallback = customFallback;
        cachedFactory = factory;
    }

    AppleRef<CoreTextFormat1> format1;
    if (SUCCEEDED(format->QueryInterface(IID_PPV_ARGS(&format1))))
    {
        format1->SetFontFallback(cachedFallback.Get());
    }
}

void ApplyFontFallback(CoreTextFactory *factory, CoreTextFormat *format, const std::vector<std::wstring> &families)
{
    if (!factory || !format)
        return;
    AppleRef<CoreTextFactory2> factory2;
    AppleRef<CoreTextFormat1> format1;
    if (FAILED(factory->QueryInterface(IID_PPV_ARGS(&factory2))) ||
        FAILED(format->QueryInterface(IID_PPV_ARGS(&format1))))
        return;
    AppleRef<CoreTextFontFallbackBuilder> builder;
    if (FAILED(factory2->CreateFontFallbackBuilder(&builder)))
        return;
    std::vector<const wchar_t *> names;
    for (const auto &family : families)
        if (!family.empty())
            names.push_back(family.c_str());
    const CORETEXT_UNICODE_RANGE range = {0, 0x10FFFF};
    if (!names.empty() && FAILED(builder->AddMapping(&range, 1, names.data(), static_cast<UINT32>(names.size()))))
        return;
    AppleRef<CoreTextFontFallback> systemFallback;
    if (SUCCEEDED(factory2->GetSystemFontFallback(&systemFallback)))
        builder->AddMappings(systemFallback.Get());
    AppleRef<CoreTextFontFallback> fallback;
    if (SUCCEEDED(builder->CreateFontFallback(&fallback)))
        format1->SetFontFallback(fallback.Get());
}

namespace
{
std::atomic<DisplayTextTransform> g_displayTextTransform{nullptr};
} // namespace

void SetDisplayTextTransform(DisplayTextTransform transform)
{
    g_displayTextTransform.store(transform, std::memory_order_release);
}

std::wstring DisplayText(const std::wstring &text)
{
    const DisplayTextTransform transform = g_displayTextTransform.load(std::memory_order_acquire);
    return transform && !text.empty() ? transform(text) : text;
}
} // namespace msimeui
