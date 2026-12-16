// CoreText 字体：Windows 字体族名到 macOS 字体的映射、字重匹配、CTFont 缓存、字体集合/族/字体对象、回退。
#include "coretext_internal.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <map>
#include <mutex>
#include <set>
#include <tuple>
#include <unordered_map>

namespace msimeui::apple::coretext
{
namespace
{
std::mutex &FontMutex()
{
    static std::mutex mutex;
    return mutex;
}

struct CFReleaser
{
    void operator()(CFTypeRef ref) const
    {
        if (ref)
            CFRelease(ref);
    }
};

std::u16string ToUtf16(const std::wstring &text)
{
    std::u16string out;
    out.reserve(text.size());
    for (wchar_t wc : text)
    {
        char32_t cp = static_cast<char32_t>(wc);
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            cp = 0xFFFD;
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        }
        else
        {
            out.push_back(static_cast<char16_t>(cp));
        }
    }
    return out;
}

// 已安装字体族（小写名 → 真名）
const std::map<std::wstring, std::wstring> &InstalledFamilies()
{
    static const std::map<std::wstring, std::wstring> families = [] {
        std::map<std::wstring, std::wstring> result;
        CFArrayRef names = CTFontManagerCopyAvailableFontFamilyNames();
        if (names)
        {
            const CFIndex count = CFArrayGetCount(names);
            for (CFIndex i = 0; i < count; ++i)
            {
                auto name = static_cast<CFStringRef>(CFArrayGetValueAtIndex(names, i));
                const std::wstring wide = ToWide(name);
                result.emplace(Lower(wide), wide);
            }
            CFRelease(names);
        }
        return result;
    }();
    return families;
}

struct Alias
{
    const wchar_t *name;
    FamilyKind kind;
    const wchar_t *target;
};

constexpr Alias kAliases[] = {
    {L"noto sans sc", FamilyKind::Real, L"PingFang SC"},
    {L"noto sans cjk sc", FamilyKind::Real, L"PingFang SC"},
    {L"source han sans sc", FamilyKind::Real, L"PingFang SC"},
    {L"microsoft yahei", FamilyKind::Real, L"PingFang SC"},
    {L"microsoft yahei ui", FamilyKind::Real, L"PingFang SC"},
    {L"\x5FAE\x8F6F\x96C5\x9ED1", FamilyKind::Real, L"PingFang SC"}, // 微软雅黑
    {L"dengxian", FamilyKind::Real, L"PingFang SC"},
    {L"\x7B49\x7EBF", FamilyKind::Real, L"PingFang SC"}, // 等线
    {L"simhei", FamilyKind::Real, L"PingFang SC"},
    {L"\x9ED1\x4F53", FamilyKind::Real, L"PingFang SC"}, // 黑体
    {L"simsun", FamilyKind::Real, L"PingFang SC"},
    {L"nsimsun", FamilyKind::Real, L"PingFang SC"},
    {L"\x5B8B\x4F53", FamilyKind::Real, L"PingFang SC"}, // 宋体
    {L"microsoft jhenghei", FamilyKind::Real, L"PingFang TC"},
    {L"microsoft jhenghei ui", FamilyKind::Real, L"PingFang TC"},
    {L"yu gothic", FamilyKind::Real, L"Hiragino Sans"},
    {L"yu gothic ui", FamilyKind::Real, L"Hiragino Sans"},
    {L"meiryo", FamilyKind::Real, L"Hiragino Sans"},
    {L"meiryo ui", FamilyKind::Real, L"Hiragino Sans"},
    {L"malgun gothic", FamilyKind::Real, L"Apple SD Gothic Neo"},
    {L"segoe ui", FamilyKind::System, nullptr},
    {L"segoe ui variable", FamilyKind::System, nullptr},
    {L"segoe ui variable text", FamilyKind::System, nullptr},
    {L"segoe ui variable display", FamilyKind::System, nullptr},
    {L"segoe ui variable small", FamilyKind::System, nullptr},
    {L"segoe ui semibold", FamilyKind::System, nullptr},
    {L"segoe ui light", FamilyKind::System, nullptr},
    {L"tahoma", FamilyKind::System, nullptr},
    {L"ms shell dlg", FamilyKind::System, nullptr},
    {L"ms shell dlg 2", FamilyKind::System, nullptr},
    {L"system-ui", FamilyKind::System, nullptr},
    {L"-apple-system", FamilyKind::System, nullptr},
    {L"sf pro", FamilyKind::System, nullptr},
    {L"sf pro text", FamilyKind::System, nullptr},
    {L"sf pro display", FamilyKind::System, nullptr},
    {L".applesystemuifont", FamilyKind::System, nullptr},
    {L"consolas", FamilyKind::Real, L"Menlo"},
    {L"cascadia mono", FamilyKind::Real, L"Menlo"},
    {L"cascadia code", FamilyKind::Real, L"Menlo"},
    {L"lucida console", FamilyKind::Real, L"Menlo"},
    {L"courier new", FamilyKind::Real, L"Menlo"},
    {L"segoe ui emoji", FamilyKind::Real, L"Apple Color Emoji"},
    {L"segoe ui symbol", FamilyKind::Real, L"Apple Color Emoji"},
    {L"noto color emoji", FamilyKind::Real, L"Apple Color Emoji"},
};

bool IsIconFamilyName(const std::wstring &lower)
{
    return lower == L"segoe fluent icons" || lower == L"segoe mdl2 assets";
}

// ---- 字体描述匹配 ----------------------------------------------------------------------------
struct MemberDesc
{
    CTFontDescriptorRef descriptor = nullptr; // +1，永不释放（缓存）
    double weight = 0.0;
    double width = 0.0;
    bool italic = false;
    std::wstring faceName;
};

double NumberTrait(CFDictionaryRef traits, CFStringRef key)
{
    double value = 0.0;
    if (traits)
    {
        auto number = static_cast<CFNumberRef>(CFDictionaryGetValue(traits, key));
        if (number)
            CFNumberGetValue(number, kCFNumberDoubleType, &value);
    }
    return value;
}

MemberDesc DescribeMember(CTFontDescriptorRef descriptor)
{
    MemberDesc member;
    CFRetain(descriptor);
    member.descriptor = descriptor;
    auto traits = static_cast<CFDictionaryRef>(CTFontDescriptorCopyAttribute(descriptor, kCTFontTraitsAttribute));
    member.weight = NumberTrait(traits, kCTFontWeightTrait);
    member.width = NumberTrait(traits, kCTFontWidthTrait);
    if (traits)
    {
        auto symbolic = static_cast<CFNumberRef>(CFDictionaryGetValue(traits, kCTFontSymbolicTrait));
        uint32_t value = 0;
        if (symbolic)
            CFNumberGetValue(symbolic, kCFNumberSInt32Type, &value);
        member.italic = (value & kCTFontItalicTrait) != 0;
        CFRelease(traits);
    }
    if (auto style = static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(descriptor, kCTFontStyleNameAttribute)))
    {
        member.faceName = ToWide(style);
        CFRelease(style);
    }
    return member;
}

// 族成员（Real）；System 族按字重现做描述。
const std::vector<MemberDesc> &MembersLocked(const std::wstring &ctFamily)
{
    static std::unordered_map<std::wstring, std::vector<MemberDesc>> cache;
    auto found = cache.find(ctFamily);
    if (found != cache.end())
        return found->second;
    std::vector<MemberDesc> members;
    CFStringRef name = CreateCFString(ctFamily);
    const void *keys[] = {kCTFontFamilyNameAttribute};
    const void *values[] = {name};
    CFDictionaryRef attributes = CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                                    &kCFTypeDictionaryValueCallBacks);
    CTFontDescriptorRef familyDescriptor = CTFontDescriptorCreateWithAttributes(attributes);
    CFSetRef mandatory = CFSetCreate(nullptr, keys, 1, &kCFTypeSetCallBacks);
    CFArrayRef matches = CTFontDescriptorCreateMatchingFontDescriptors(familyDescriptor, mandatory);
    if (matches)
    {
        const CFIndex count = CFArrayGetCount(matches);
        for (CFIndex i = 0; i < count; ++i)
            members.push_back(
                DescribeMember(static_cast<CTFontDescriptorRef>(CFArrayGetValueAtIndex(matches, i))));
        CFRelease(matches);
    }
    std::sort(members.begin(), members.end(),
              [](const MemberDesc &a, const MemberDesc &b) { return a.weight < b.weight; });
    CFRelease(mandatory);
    CFRelease(familyDescriptor);
    CFRelease(attributes);
    CFRelease(name);
    return cache.emplace(ctFamily, std::move(members)).first->second;
}

struct MatchResult
{
    CTFontDescriptorRef descriptor = nullptr; // +0（缓存持有）
    double weight = 0.0;
    bool syntheticItalic = false;
};

CTFontDescriptorRef SystemDescriptorLocked(double weight, bool italic)
{
    static std::map<std::pair<int, bool>, CTFontDescriptorRef> cache;
    const int key = static_cast<int>(std::lround(weight * 1000.0));
    auto found = cache.find({key, italic});
    if (found != cache.end())
        return found->second;
    CTFontRef base = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 12.0, nullptr);
    CTFontDescriptorRef baseDescriptor = CTFontCopyFontDescriptor(base);
    CFNumberRef weightNumber = CFNumberCreate(nullptr, kCFNumberDoubleType, &weight);
    uint32_t symbolic = italic ? kCTFontItalicTrait : 0;
    CFNumberRef symbolicNumber = CFNumberCreate(nullptr, kCFNumberSInt32Type, &symbolic);
    const void *traitKeys[] = {kCTFontWeightTrait, kCTFontSymbolicTrait};
    const void *traitValues[] = {weightNumber, symbolicNumber};
    CFDictionaryRef traits = CFDictionaryCreate(nullptr, traitKeys, traitValues, italic ? 2 : 1,
                                                &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    const void *keys[] = {kCTFontTraitsAttribute};
    const void *values[] = {traits};
    CFDictionaryRef attributes = CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                                    &kCFTypeDictionaryValueCallBacks);
    CTFontDescriptorRef descriptor = CTFontDescriptorCreateCopyWithAttributes(baseDescriptor, attributes);
    CFRelease(attributes);
    CFRelease(traits);
    CFRelease(symbolicNumber);
    CFRelease(weightNumber);
    CFRelease(baseDescriptor);
    CFRelease(base);
    cache[{key, italic}] = descriptor;
    return descriptor;
}

MatchResult MatchLocked(const ResolvedFamily &family, CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STYLE style)
{
    const bool wantItalic = style != CORETEXT_FONT_STYLE_NORMAL;
    const double target = CoreTextWeightToCT(weight);
    MatchResult result;
    if (family.kind != FamilyKind::Real)
    {
        result.descriptor = SystemDescriptorLocked(target, wantItalic);
        result.weight = target;
        return result;
    }
    const std::vector<MemberDesc> &members = MembersLocked(family.ctFamily);
    if (members.empty())
    {
        result.descriptor = SystemDescriptorLocked(target, wantItalic);
        result.weight = target;
        return result;
    }
    const MemberDesc *best = nullptr;
    double bestScore = 1e9;
    for (const MemberDesc &member : members)
    {
        // 斜体匹配优先，其次宽度接近正常，最后字重最近；字重相同距离时取较重（CSS 规则对 >400 的请求）。
        double score = std::fabs(member.weight - target) * 10.0;
        if (member.italic != wantItalic)
            score += 100.0;
        score += std::fabs(member.width) * 50.0;
        if (target >= 0.0 && member.weight < target)
            score += 0.01;
        if (score < bestScore)
        {
            bestScore = score;
            best = &member;
        }
    }
    result.descriptor = best->descriptor;
    result.weight = best->weight;
    result.syntheticItalic = wantItalic && !best->italic;
    return result;
}

CFArrayRef CreateCascadeArray(const std::vector<std::wstring> &families)
{
    CFMutableArrayRef array = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
    for (const std::wstring &family : families)
    {
        CFStringRef name = CreateCFString(family);
        const void *keys[] = {kCTFontFamilyNameAttribute};
        const void *values[] = {name};
        CFDictionaryRef attributes = CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                                        &kCFTypeDictionaryValueCallBacks);
        CTFontDescriptorRef descriptor = CTFontDescriptorCreateWithAttributes(attributes);
        CFArrayAppendValue(array, descriptor);
        CFRelease(descriptor);
        CFRelease(attributes);
        CFRelease(name);
    }
    return array;
}

// ---- COM 对象 ----------------------------------------------------------------------------------
class LocalizedStrings final : public msimeui::apple::com::ComObject<CoreTextLocalizedStrings>
{
  public:
    explicit LocalizedStrings(std::wstring value) : value_(std::move(value))
    {
    }
    UINT32 STDMETHODCALLTYPE GetCount() override
    {
        return 1;
    }
    HRESULT STDMETHODCALLTYPE FindLocaleName(const WCHAR *localeName, UINT32 *index, BOOL *exists) override
    {
        if (!index || !exists)
            return E_INVALIDARG;
        *index = 0;
        *exists = localeName && Lower(localeName) == L"en-us";
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLocaleNameLength(UINT32 index, UINT32 *length) override
    {
        if (index != 0 || !length)
            return E_INVALIDARG;
        *length = 5;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32 index, WCHAR *localeName, UINT32 size) override
    {
        if (index != 0)
            return E_INVALIDARG;
        return Copy(L"en-us", localeName, size);
    }
    HRESULT STDMETHODCALLTYPE GetStringLength(UINT32 index, UINT32 *length) override
    {
        if (index != 0 || !length)
            return E_INVALIDARG;
        *length = static_cast<UINT32>(value_.size());
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetString(UINT32 index, WCHAR *buffer, UINT32 size) override
    {
        if (index != 0)
            return E_INVALIDARG;
        return Copy(value_, buffer, size);
    }

  private:
    static HRESULT Copy(const std::wstring &value, WCHAR *buffer, UINT32 size)
    {
        if (!buffer || size < value.size() + 1)
            return E_NOT_SUFFICIENT_BUFFER;
        std::wmemcpy(buffer, value.c_str(), value.size() + 1);
        return S_OK;
    }
    std::wstring value_;
};

class FontFamilyObject;

class FontObject final : public msimeui::apple::com::ComObject<CoreTextFont>
{
  public:
    FontObject(std::wstring familyName, ResolvedFamily resolved, CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STYLE style,
               std::wstring faceName)
        : familyName_(std::move(familyName)), resolved_(std::move(resolved)), weight_(weight), style_(style),
          faceName_(std::move(faceName))
    {
    }

    HRESULT STDMETHODCALLTYPE GetFontFamily(CoreTextFontFamily **fontFamily) override;
    CORETEXT_FONT_WEIGHT STDMETHODCALLTYPE GetWeight() override
    {
        return weight_;
    }
    CORETEXT_FONT_STRETCH STDMETHODCALLTYPE GetStretch() override
    {
        return CORETEXT_FONT_STRETCH_NORMAL;
    }
    CORETEXT_FONT_STYLE STDMETHODCALLTYPE GetStyle() override
    {
        return style_;
    }
    BOOL STDMETHODCALLTYPE IsSymbolFont() override
    {
        return resolved_.kind == FamilyKind::Icon;
    }
    HRESULT STDMETHODCALLTYPE GetFaceNames(CoreTextLocalizedStrings **names) override
    {
        return msimeui::apple::com::Hand(new LocalizedStrings(faceName_.empty() ? L"Regular" : faceName_), names);
    }
    CORETEXT_FONT_SIMULATIONS STDMETHODCALLTYPE GetSimulations() override
    {
        return CORETEXT_FONT_SIMULATIONS_NONE;
    }
    void STDMETHODCALLTYPE GetMetrics(CORETEXT_FONT_METRICS *metrics) override
    {
        if (!metrics)
            return;
        *metrics = {};
        if (resolved_.kind == FamilyKind::Icon)
        {
            metrics->designUnitsPerEm = 2048;
            metrics->ascent = static_cast<UINT16>(2048 * kIconAscentEm);
            metrics->descent = static_cast<UINT16>(2048 * kIconDescentEm);
            metrics->capHeight = 2048;
            metrics->xHeight = 1024;
            metrics->underlinePosition = -100;
            metrics->underlineThickness = 100;
            metrics->strikethroughPosition = 600;
            metrics->strikethroughThickness = 100;
            return;
        }
        CTFontRef probe = GetFont(familyName_, weight_, style_, CORETEXT_FONT_STRETCH_NORMAL, 16.0f);
        const unsigned upem = CTFontGetUnitsPerEm(probe);
        CTFontRef font = GetFont(familyName_, weight_, style_, CORETEXT_FONT_STRETCH_NORMAL, static_cast<FLOAT>(upem));
        metrics->designUnitsPerEm = static_cast<UINT16>(upem);
        metrics->ascent = static_cast<UINT16>(std::lround(CTFontGetAscent(font)));
        metrics->descent = static_cast<UINT16>(std::lround(CTFontGetDescent(font)));
        metrics->lineGap = static_cast<INT16>(std::lround(CTFontGetLeading(font)));
        metrics->capHeight = static_cast<UINT16>(std::lround(CTFontGetCapHeight(font)));
        metrics->xHeight = static_cast<UINT16>(std::lround(CTFontGetXHeight(font)));
        metrics->underlinePosition = static_cast<INT16>(std::lround(CTFontGetUnderlinePosition(font)));
        metrics->underlineThickness = static_cast<UINT16>(std::lround(CTFontGetUnderlineThickness(font)));
        metrics->strikethroughPosition = static_cast<INT16>(std::lround(CTFontGetXHeight(font) * 0.5));
        metrics->strikethroughThickness = metrics->underlineThickness;
    }
    HRESULT STDMETHODCALLTYPE HasCharacter(UINT32 unicodeValue, BOOL *exists) override
    {
        if (!exists)
            return E_INVALIDARG;
        if (resolved_.kind == FamilyKind::Icon)
        {
            *exists = IconHasCodepoint(unicodeValue);
            return S_OK;
        }
        *exists = FontHasCodepoint(GetFont(familyName_, weight_, style_, CORETEXT_FONT_STRETCH_NORMAL, 16.0f),
                                   unicodeValue);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CreateFontFace(CoreTextFontFace **) override
    {
        return E_NOTIMPL;
    }

    static bool FontHasCodepoint(CTFontRef font, UINT32 cp)
    {
        UniChar units[2];
        CFIndex count = 1;
        if (cp >= 0x10000 && cp <= 0x10FFFF)
        {
            const UINT32 v = cp - 0x10000;
            units[0] = static_cast<UniChar>(0xD800 + (v >> 10));
            units[1] = static_cast<UniChar>(0xDC00 + (v & 0x3FF));
            count = 2;
        }
        else
        {
            units[0] = static_cast<UniChar>(cp);
        }
        CGGlyph glyphs[2] = {};
        return font && CTFontGetGlyphsForCharacters(font, units, glyphs, count) && glyphs[0] != 0;
    }

    const std::wstring &FamilyName() const
    {
        return familyName_;
    }

  private:
    std::wstring familyName_;
    ResolvedFamily resolved_;
    CORETEXT_FONT_WEIGHT weight_;
    CORETEXT_FONT_STYLE style_;
    std::wstring faceName_;
};

class FontFamilyObject final : public msimeui::apple::com::ComObject<CoreTextFontFamily>
{
  public:
    explicit FontFamilyObject(std::wstring name) : name_(std::move(name)), resolved_(ResolveFamily(name_))
    {
    }
    HRESULT STDMETHODCALLTYPE GetFontCollection(CoreTextFontCollection **collection) override
    {
        return CreateSystemFontCollection(collection);
    }
    UINT32 STDMETHODCALLTYPE GetFontCount() override
    {
        return static_cast<UINT32>(Members().size());
    }
    HRESULT STDMETHODCALLTYPE GetFont(UINT32 index, CoreTextFont **font) override
    {
        const auto &members = Members();
        if (index >= members.size())
            return E_INVALIDARG;
        return msimeui::apple::com::Hand(
            new FontObject(name_, resolved_, members[index].weight, members[index].style, members[index].faceName),
            font);
    }
    HRESULT STDMETHODCALLTYPE GetFamilyNames(CoreTextLocalizedStrings **names) override
    {
        return msimeui::apple::com::Hand(new LocalizedStrings(name_), names);
    }
    HRESULT STDMETHODCALLTYPE GetFirstMatchingFont(CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STRETCH,
                                                   CORETEXT_FONT_STYLE style, CoreTextFont **font) override
    {
        if (!font)
            return E_INVALIDARG;
        const CORETEXT_FONT_WEIGHT matched =
            resolved_.kind == FamilyKind::Icon ? CORETEXT_FONT_WEIGHT_NORMAL : MatchedWeight(resolved_, weight, style);
        return msimeui::apple::com::Hand(new FontObject(name_, resolved_, matched, style, L""), font);
    }
    HRESULT STDMETHODCALLTYPE GetMatchingFonts(CORETEXT_FONT_WEIGHT, CORETEXT_FONT_STRETCH, CORETEXT_FONT_STYLE,
                                               CoreTextFontList **) override
    {
        return E_NOTIMPL;
    }

  private:
    const std::vector<FamilyMember> &Members()
    {
        if (!membersLoaded_)
        {
            members_ = FamilyMembers(resolved_);
            membersLoaded_ = true;
        }
        return members_;
    }
    std::wstring name_;
    ResolvedFamily resolved_;
    bool membersLoaded_ = false;
    std::vector<FamilyMember> members_;
};

HRESULT FontObject::GetFontFamily(CoreTextFontFamily **fontFamily)
{
    return msimeui::apple::com::Hand(new FontFamilyObject(familyName_), fontFamily);
}

// 系统字体集合：已安装的族按名字排序，查到的别名追加在后面。
class FontCollection final : public msimeui::apple::com::ComObject<CoreTextFontCollection>
{
  public:
    FontCollection()
    {
        for (const auto &entry : InstalledFamilies())
            names_.push_back(entry.second);
    }
    UINT32 STDMETHODCALLTYPE GetFontFamilyCount() override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return static_cast<UINT32>(names_.size());
    }
    HRESULT STDMETHODCALLTYPE GetFontFamily(UINT32 index, CoreTextFontFamily **fontFamily) override
    {
        std::wstring name;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (index >= names_.size())
                return E_INVALIDARG;
            name = names_[index];
        }
        return msimeui::apple::com::Hand(new FontFamilyObject(name), fontFamily);
    }
    HRESULT STDMETHODCALLTYPE FindFamilyName(const WCHAR *familyName, UINT32 *index, BOOL *exists) override
    {
        if (!familyName || !index || !exists)
            return E_INVALIDARG;
        *index = UINT32_MAX;
        *exists = FALSE;
        const std::wstring name = familyName;
        if (!ResolveFamily(name).exists)
            return S_OK;
        const std::wstring lower = Lower(name);
        std::lock_guard<std::mutex> lock(mutex_);
        for (size_t i = 0; i < names_.size(); ++i)
        {
            if (Lower(names_[i]) == lower)
            {
                *index = static_cast<UINT32>(i);
                *exists = TRUE;
                return S_OK;
            }
        }
        names_.push_back(name);
        *index = static_cast<UINT32>(names_.size() - 1);
        *exists = TRUE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFontFromFontFace(CoreTextFontFace *, CoreTextFont **) override
    {
        return E_NOTIMPL;
    }

  private:
    std::mutex mutex_;
    std::vector<std::wstring> names_;
};
} // namespace

// ---- 字符串 ----------------------------------------------------------------------------------
std::wstring ToWide(CFStringRef string)
{
    if (!string)
        return {};
    const CFIndex length = CFStringGetLength(string);
    std::u16string units(static_cast<size_t>(length), u'\0');
    CFStringGetCharacters(string, CFRangeMake(0, length), reinterpret_cast<UniChar *>(units.data()));
    std::wstring out;
    out.reserve(units.size());
    for (size_t i = 0; i < units.size(); ++i)
    {
        char32_t c = units[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < units.size() && units[i + 1] >= 0xDC00 && units[i + 1] <= 0xDFFF)
        {
            c = 0x10000 + ((c - 0xD800) << 10) + (units[i + 1] - 0xDC00);
            ++i;
        }
        out.push_back(static_cast<wchar_t>(c));
    }
    return out;
}

CFStringRef CreateCFString(const std::wstring &text)
{
    const std::u16string units = ToUtf16(text);
    return CFStringCreateWithCharacters(nullptr, reinterpret_cast<const UniChar *>(units.data()),
                                        static_cast<CFIndex>(units.size()));
}

std::wstring Lower(const std::wstring &text)
{
    std::wstring out = text;
    for (wchar_t &c : out)
        c = static_cast<wchar_t>(std::towlower(static_cast<wint_t>(c)));
    return out;
}

ResolvedFamily ResolveFamily(const std::wstring &name)
{
    ResolvedFamily result;
    const std::wstring lower = Lower(name);
    if (IsIconFamilyName(lower))
    {
        result.kind = FamilyKind::Icon;
        result.exists = true;
        return result;
    }
    const auto &installed = InstalledFamilies();
    auto found = installed.find(lower);
    if (found != installed.end())
    {
        result.kind = FamilyKind::Real;
        result.ctFamily = found->second;
        result.exists = true;
        return result;
    }
    for (const Alias &alias : kAliases)
    {
        if (lower == alias.name)
        {
            result.kind = alias.kind;
            result.exists = true;
            if (alias.kind == FamilyKind::Real)
            {
                auto target = installed.find(Lower(alias.target));
                if (target == installed.end())
                {
                    result.kind = FamilyKind::System;
                }
                else
                {
                    result.ctFamily = target->second;
                }
            }
            return result;
        }
    }
    // 不认识的族：像 CoreText 一样退回默认字体（这里是系统字体），但 FindFamilyName 报告不存在。
    result.kind = FamilyKind::System;
    result.exists = false;
    return result;
}

namespace
{
// CSS/Apple 对照：100 ultraLight … 900 black
constexpr std::pair<double, double> kWeightTable[] = {
    {100.0, -0.8}, {200.0, -0.6}, {300.0, -0.4}, {400.0, 0.0},  {500.0, 0.23},
    {600.0, 0.3},  {700.0, 0.4},  {800.0, 0.56}, {900.0, 0.62}, {950.0, 0.7},
};
} // namespace

double CoreTextWeightToCT(UINT32 weight)
{
    const double w = std::clamp(static_cast<double>(weight), 100.0, 950.0);
    for (size_t i = 0; i + 1 < std::size(kWeightTable); ++i)
    {
        const auto &a = kWeightTable[i];
        const auto &b = kWeightTable[i + 1];
        if (w <= b.first)
            return a.second + (b.second - a.second) * (w - a.first) / (b.first - a.first);
    }
    return kWeightTable[std::size(kWeightTable) - 1].second;
}

CORETEXT_FONT_WEIGHT CTWeightToCoreText(double weight)
{
    const double w = std::clamp(weight, -0.8, 0.7);
    for (size_t i = 0; i + 1 < std::size(kWeightTable); ++i)
    {
        const auto &a = kWeightTable[i];
        const auto &b = kWeightTable[i + 1];
        if (w <= b.second)
        {
            const double value = a.first + (b.first - a.first) * (w - a.second) / (b.second - a.second);
            return static_cast<CORETEXT_FONT_WEIGHT>(static_cast<UINT32>(std::lround(value / 50.0) * 50));
        }
    }
    return CORETEXT_FONT_WEIGHT_ULTRA_BLACK;
}

CORETEXT_FONT_WEIGHT MatchedWeight(const ResolvedFamily &family, CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STYLE style)
{
    if (family.kind != FamilyKind::Real)
        return weight;
    std::lock_guard<std::mutex> lock(FontMutex());
    return CTWeightToCoreText(MatchLocked(family, weight, style).weight);
}

std::vector<FamilyMember> FamilyMembers(const ResolvedFamily &family)
{
    std::vector<FamilyMember> result;
    if (family.kind != FamilyKind::Real)
    {
        for (UINT32 w : {300u, 400u, 500u, 600u, 700u})
            result.push_back({static_cast<CORETEXT_FONT_WEIGHT>(w), CORETEXT_FONT_STYLE_NORMAL, L""});
        if (family.kind == FamilyKind::Icon)
            result.resize(1), result[0].weight = CORETEXT_FONT_WEIGHT_NORMAL;
        return result;
    }
    std::lock_guard<std::mutex> lock(FontMutex());
    for (const MemberDesc &member : MembersLocked(family.ctFamily))
        result.push_back({CTWeightToCoreText(member.weight),
                          member.italic ? CORETEXT_FONT_STYLE_ITALIC : CORETEXT_FONT_STYLE_NORMAL, member.faceName});
    return result;
}

CTFontRef GetFont(const std::wstring &family, CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STYLE style,
                  CORETEXT_FONT_STRETCH, FLOAT size, const std::vector<std::wstring> *cascadeFamilies)
{
    struct Key
    {
        std::wstring family;
        UINT32 weight;
        UINT32 style;
        float size;
        std::wstring cascade;
        bool operator<(const Key &other) const
        {
            return std::tie(family, weight, style, size, cascade) <
                   std::tie(other.family, other.weight, other.style, other.size, other.cascade);
        }
    };
    Key key{Lower(family), static_cast<UINT32>(weight), static_cast<UINT32>(style), size, {}};
    if (cascadeFamilies)
        for (const std::wstring &name : *cascadeFamilies)
            key.cascade += name + L"\n";

    std::lock_guard<std::mutex> lock(FontMutex());
    static std::map<Key, CTFontRef> cache;
    auto found = cache.find(key);
    if (found != cache.end())
        return found->second;

    const ResolvedFamily resolved = ResolveFamily(family);
    const MatchResult match = MatchLocked(resolved, weight, style);
    CTFontDescriptorRef descriptor = match.descriptor;
    CFRetain(descriptor);
    if (cascadeFamilies && !cascadeFamilies->empty())
    {
        CFArrayRef cascade = CreateCascadeArray(*cascadeFamilies);
        const void *keys[] = {kCTFontCascadeListAttribute};
        const void *values[] = {cascade};
        CFDictionaryRef attributes = CFDictionaryCreate(nullptr, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
                                                        &kCFTypeDictionaryValueCallBacks);
        CTFontDescriptorRef withCascade = CTFontDescriptorCreateCopyWithAttributes(descriptor, attributes);
        CFRelease(attributes);
        CFRelease(cascade);
        CFRelease(descriptor);
        descriptor = withCascade;
    }
    const CGFloat pointSize = size > 0.0f ? size : 12.0f;
    CTFontRef font = nullptr;
    if (match.syntheticItalic)
    {
        const CGAffineTransform skew = CGAffineTransformMake(1.0, 0.0, 0.2126, 1.0, 0.0, 0.0);
        font = CTFontCreateWithFontDescriptor(descriptor, pointSize, &skew);
    }
    else
    {
        font = CTFontCreateWithFontDescriptor(descriptor, pointSize, nullptr);
    }
    CFRelease(descriptor);
    cache.emplace(std::move(key), font);
    return font;
}

// ---- 回退 ------------------------------------------------------------------------------------
const std::vector<std::wstring> &FontFallback::CascadeFamilies()
{
    if (!cascadeBuilt_)
    {
        cascadeBuilt_ = true;
        for (const FallbackMapping &mapping : mappings)
        {
            for (const std::wstring &family : mapping.families)
            {
                const ResolvedFamily resolved = ResolveFamily(family);
                if (!resolved.exists || resolved.kind != FamilyKind::Real)
                    continue;
                if (std::find(cascade_.begin(), cascade_.end(), resolved.ctFamily) == cascade_.end())
                    cascade_.push_back(resolved.ctFamily);
            }
        }
    }
    return cascade_;
}

HRESULT STDMETHODCALLTYPE FontFallback::MapCharacters(CoreTextAnalysisSource *analysisSource, UINT32 textPosition,
                                                      UINT32 textLength, CoreTextFontCollection *,
                                                      const WCHAR *baseFamilyName, CORETEXT_FONT_WEIGHT baseWeight,
                                                      CORETEXT_FONT_STYLE baseStyle, CORETEXT_FONT_STRETCH baseStretch,
                                                      UINT32 *mappedLength, CoreTextFont **mappedFont, FLOAT *scale)
{
    if (!analysisSource || !mappedLength || !mappedFont)
        return E_INVALIDARG;
    *mappedLength = 0;
    *mappedFont = nullptr;
    if (scale)
        *scale = 1.0f;
    if (textLength == 0)
        return S_OK;
    std::wstring text;
    UINT32 position = textPosition;
    while (text.size() < textLength)
    {
        const WCHAR *chunk = nullptr;
        UINT32 chunkLength = 0;
        if (FAILED(analysisSource->GetTextAtPosition(position, &chunk, &chunkLength)) || !chunk || chunkLength == 0)
            break;
        chunkLength = std::min(chunkLength, textLength - static_cast<UINT32>(text.size()));
        text.append(chunk, chunkLength);
        position += chunkLength;
    }
    if (text.empty())
        return S_OK;

    const auto inRanges = [](const FallbackMapping &mapping, UINT32 cp) {
        for (const CORETEXT_UNICODE_RANGE &range : mapping.ranges)
            if (cp >= range.first && cp <= range.last)
                return true;
        return false;
    };
    const UINT32 first = static_cast<UINT32>(text[0]);
    for (const FallbackMapping &mapping : mappings)
    {
        if (!inRanges(mapping, first))
            continue;
        for (const std::wstring &family : mapping.families)
        {
            const ResolvedFamily resolved = ResolveFamily(family);
            if (!resolved.exists)
                continue;
            AppleRef<CoreTextFont> font;
            CreateFontObject(family, baseWeight, baseStyle, font.GetAddressOf());
            BOOL has = FALSE;
            if (!font || FAILED(font->HasCharacter(first, &has)) || !has)
                continue;
            UINT32 length = 1;
            while (length < text.size())
            {
                const UINT32 cp = static_cast<UINT32>(text[length]);
                BOOL next = FALSE;
                if (!inRanges(mapping, cp) || FAILED(font->HasCharacter(cp, &next)) || !next)
                    break;
                ++length;
            }
            *mappedLength = length;
            *mappedFont = font.Detach();
            return S_OK;
        }
    }
    if (includesSystem)
    {
        CTFontRef base = GetFont(baseFamilyName ? baseFamilyName : L"Segoe UI", baseWeight, baseStyle, baseStretch,
                                 16.0f);
        CFStringRef string = CreateCFString(text);
        const CFIndex firstUnits = first >= 0x10000 ? 2 : 1;
        CTFontRef picked = CTFontCreateForString(base, string, CFRangeMake(0, firstUnits));
        CFRelease(string);
        if (picked)
        {
            UINT32 length = 1;
            while (length < text.size() && FontObject::FontHasCodepoint(picked, static_cast<UINT32>(text[length])))
                ++length;
            *mappedLength = length;
            const HRESULT hr = CreateFontObjectForCTFont(picked, mappedFont);
            CFRelease(picked);
            return hr;
        }
    }
    *mappedLength = 1;
    return S_OK;
}

HRESULT CreateSystemFontCollection(CoreTextFontCollection **collection)
{
    if (!collection)
        return E_INVALIDARG;
    static FontCollection *shared = new FontCollection();
    shared->AddRef();
    *collection = shared;
    return S_OK;
}

HRESULT CreateFontObject(const std::wstring &familyName, CORETEXT_FONT_WEIGHT weight, CORETEXT_FONT_STYLE style,
                         CoreTextFont **font)
{
    const ResolvedFamily resolved = ResolveFamily(familyName);
    const CORETEXT_FONT_WEIGHT matched =
        resolved.kind == FamilyKind::Icon ? CORETEXT_FONT_WEIGHT_NORMAL : MatchedWeight(resolved, weight, style);
    return msimeui::apple::com::Hand(new FontObject(familyName, resolved, matched, style, L""), font);
}

HRESULT CreateFontObjectForCTFont(CTFontRef ctFont, CoreTextFont **font)
{
    CFStringRef family = CTFontCopyFamilyName(ctFont);
    std::wstring name = ToWide(family);
    if (family)
        CFRelease(family);
    // CoreText 回退选出的私有变体（".Apple Color Emoji UI" 等）报告成对应的公开族名。
    if (!name.empty() && name[0] == L'.')
    {
        std::wstring stripped = name.substr(1);
        if (stripped.size() > 3 && stripped.compare(stripped.size() - 3, 3, L" UI") == 0)
            stripped.resize(stripped.size() - 3);
        if (InstalledFamilies().count(Lower(stripped)))
            name = InstalledFamilies().at(Lower(stripped));
    }
    double weight = 0.0;
    CFDictionaryRef traits = CTFontCopyTraits(ctFont);
    weight = NumberTrait(traits, kCTFontWeightTrait);
    const bool italic = (CTFontGetSymbolicTraits(ctFont) & kCTFontItalicTrait) != 0;
    if (traits)
        CFRelease(traits);
    return msimeui::apple::com::Hand(new FontObject(name, ResolveFamily(name), CTWeightToCoreText(weight),
                                           italic ? CORETEXT_FONT_STYLE_ITALIC : CORETEXT_FONT_STYLE_NORMAL, L""),
                            font);
}

const std::vector<std::wstring> *CascadeOf(const FormatProps &props)
{
    if (!props.fallback)
        return nullptr;
    auto *fallback = dynamic_cast<FontFallback *>(props.fallback.Get());
    if (!fallback)
        return nullptr;
    const auto &cascade = fallback->CascadeFamilies();
    return cascade.empty() ? nullptr : &cascade;
}

CTFontRef FormatPrimaryFont(const FormatProps &props)
{
    return GetFont(props.family, props.weight, props.style, props.stretch, props.size, CascadeOf(props));
}
} // namespace msimeui::apple::coretext
