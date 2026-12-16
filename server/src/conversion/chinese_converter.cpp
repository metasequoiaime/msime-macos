#include "chinese_converter.h"

#include "opencc_character_tables.h"

#include "platform/mac/app_paths.h"

#include <CoreFoundation/CoreFoundation.h>
#include <filesystem>
#include <iterator>
#include <memory>
#include <mutex>
// OpenCC 的 Dict.hpp 里有未使用参数的默认实现（参考实现在 MSVC /W4 下压 C4100）。
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#include <MarisaDict.hpp>
#pragma clang diagnostic pop
#include <SimpleConverter.hpp>
#include <UTF8Util.hpp>
#include <algorithm>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ChineseConverter
{
namespace
{
// macOS：参考实现取 exe 旁边的 assets/opencc；这里取资源目录（.app 的 Contents/Resources，
// 命令行工具与测试是可执行文件所在目录）下的 assets/opencc。
std::filesystem::path ResourceDirectory()
{
    const std::filesystem::path base = msime::mac::ResourceDirectory();
    if (base.empty())
        return {};
    return base / "assets" / "opencc";
}

/** 一份 OpenCC 配置，第一次使用时载入；载入失败后保持为空，不再重试。 */
struct LazyConverter
{
    const char *config_file;
    std::once_flag once;
    std::unique_ptr<opencc::SimpleConverter> converter;
};

LazyConverter g_standard{"s2t.json"};
LazyConverter g_taiwan{"t2tw.json"};
LazyConverter g_hong_kong{"t2hk.json"};
LazyConverter g_to_simplified{"t2s.json"};

opencc::SimpleConverter *Loaded(LazyConverter &lazy)
{
    std::call_once(lazy.once, [&lazy] {
        try
        {
            const auto resources = ResourceDirectory();
            if (!resources.empty())
                lazy.converter = std::make_unique<opencc::SimpleConverter>(
                    lazy.config_file, std::vector<std::string>{resources.string()});
        }
        catch (...)
        {
            lazy.converter.reset();
        }
    });
    return lazy.converter.get();
}

std::string ConvertOrKeep(LazyConverter &lazy, const std::string &text)
{
    if (text.empty())
        return text;
    try
    {
        if (auto *converter = Loaded(lazy))
            return converter->Convert(text);
    }
    catch (...)
    {
    }
    return text;
}

/** 一份单字字表，第一次使用时载入；载入失败后保持为空，不再重试。 */
struct LazyCharacterTable
{
    const wchar_t *file_name;
    std::once_flag once;
    std::shared_ptr<opencc::MarisaDict> table;
};

LazyCharacterTable g_simplified_to_traditional{L"STCharacters.ocd2"};
LazyCharacterTable g_traditional_to_simplified{L"TSCharacters.ocd2"};

const opencc::MarisaDict *Loaded(LazyCharacterTable &lazy)
{
    std::call_once(lazy.once, [&lazy] {
        try
        {
            const auto resources = ResourceDirectory();
            if (!resources.empty())
                lazy.table =
                    opencc::SerializableDict::NewFromFile<opencc::MarisaDict>((resources / lazy.file_name).string());
        }
        catch (...)
        {
            lazy.table.reset();
        }
    });
    return lazy.table.get();
}

// 一个字在繁转简字表里转成别的字。条目的第一个值是 OpenCC 繁转简取的那一个。
bool ConvertsToAnotherCharacter(const opencc::MarisaDict &table, std::string_view character)
{
    const auto entry = table.Match(character.data(), character.size());
    return !entry.IsNull() && entry.Get()->GetDefault() != character;
}

std::string CFStringToAscii(CFStringRef text)
{
    if (text == nullptr)
        return {};
    char buffer[64]{};
    if (!CFStringGetCString(text, buffer, sizeof(buffer), kCFStringEncodingASCII))
        return {};
    return buffer;
}

// 参考实现读 GetUserDefaultGeoName（「所在地」两字母码）。macOS 对应的是「语言与地区 → 地区」。
std::string UserLocation()
{
    CFLocaleRef locale = CFLocaleCopyCurrent();
    if (locale == nullptr)
        return {};
    const auto country = static_cast<CFStringRef>(CFLocaleGetValue(locale, kCFLocaleCountryCode));
    std::string result = CFStringToAscii(country);
    CFRelease(locale);
    return result;
}

// 参考实现读 GetUserDefaultLocaleName（"zh-TW"）。CFLocale 的标识符形如 "zh-Hant_TW" / "zh_TW@calendar=…"，
// 去掉 @ 之后的关键字、把 '_' 换成 '-'，得到 ResolveTraditionalRegion 认的 BCP 47 形式。
std::string UserLocale()
{
    CFLocaleRef locale = CFLocaleCopyCurrent();
    if (locale == nullptr)
        return {};
    std::string identifier = CFStringToAscii(CFLocaleGetIdentifier(locale));
    CFRelease(locale);
    identifier = identifier.substr(0, identifier.find('@'));
    std::replace(identifier.begin(), identifier.end(), '_', '-');
    return identifier;
}

CachedTraditionalRegion g_user_region{SystemRegionSettingReaders()};

// 定义在转换器、字表与地区缓存之后，进程退出时先于它们析构；析构时等线程结束，
// 免得它还在给那些对象赋值时它们已被析构。
BackgroundTask g_background_preload([] {
    Preload();
    (void)UserTraditionalRegion();
});
} // namespace

std::string ToTraditional(const std::string &text)
{
    return ConvertOrKeep(g_standard, text);
}

TraditionalForms ToTraditionalForms(const std::string &simplified)
{
    TraditionalForms forms;
    forms.standard = ConvertOrKeep(g_standard, simplified);
    forms.taiwan = ConvertOrKeep(g_taiwan, forms.standard);
    forms.hong_kong = ConvertOrKeep(g_hong_kong, forms.standard);
    return forms;
}

std::vector<std::string> CharacterTableSpellings(const std::string &character)
{
    if (character.empty())
        return {};
    try
    {
        if (const auto *table = Loaded(g_simplified_to_traditional))
        {
            const auto entry = table->Match(character.c_str(), character.size());
            if (!entry.IsNull())
                return entry.Get()->Values();
        }
    }
    catch (...)
    {
    }
    return {};
}

bool IsSimplifiedSpelling(const std::string &text)
{
    try
    {
        const auto *table = Loaded(g_traditional_to_simplified);
        if (table == nullptr)
            return true;
        for (size_t offset = 0; offset < text.size();)
        {
            // 不合法的首字节按一个字节算，截断在末尾的字按剩下的字节算，保证前进且不越界。
            const size_t length =
                std::min(std::max<size_t>(opencc::UTF8Util::NextCharLengthNoException(text.c_str() + offset), 1),
                         text.size() - offset);
            if (ConvertsToAnotherCharacter(*table, std::string_view(text).substr(offset, length)))
                return false;
            offset += length;
        }
    }
    catch (...)
    {
    }
    return true;
}

std::string TraditionalToSimplifiedCharacter(const std::string &character)
{
    if (character.empty())
        return {};
    try
    {
        if (const auto *table = Loaded(g_traditional_to_simplified))
        {
            const auto entry = table->Match(character.c_str(), character.size());
            if (!entry.IsNull())
                return entry.Get()->GetDefault();
        }
    }
    catch (...)
    {
    }
    return {};
}

bool IsIndependentSimplifiedCharacter(const std::string &character)
{
    return !character.empty() && TraditionalToSimplifiedCharacter(character) == character;
}

void Preload()
{
    Loaded(g_standard);
    Loaded(g_taiwan);
    Loaded(g_hong_kong);
    Loaded(g_simplified_to_traditional);
    Loaded(g_traditional_to_simplified);
}

BackgroundTask::BackgroundTask(std::function<void()> work) : work_(std::move(work))
{
}

BackgroundTask::~BackgroundTask()
{
    Join();
}

void BackgroundTask::Start()
{
    std::lock_guard lock(mutex_);
    if (started_)
        return;
    started_ = true;
    thread_ = std::thread(work_);
}

void BackgroundTask::Join()
{
    std::lock_guard lock(mutex_);
    if (thread_.joinable())
        thread_.join();
}

void PreloadInBackground()
{
    g_background_preload.Start();
}

void JoinBackgroundPreload()
{
    g_background_preload.Join();
}

RegionSettingReaders SystemRegionSettingReaders()
{
    RegionSettingReaders readers;
    readers.location = UserLocation;
    readers.locale = UserLocale;
    return readers;
}

CachedTraditionalRegion::CachedTraditionalRegion(RegionSettingReaders readers) : readers_(std::move(readers))
{
}

FanyImeIpc::TraditionalRegion CachedTraditionalRegion::Get()
{
    std::call_once(once_, [this] {
        const auto read = [](const std::function<std::string()> &reader) { return reader ? reader() : std::string(); };
        const std::string location = read(readers_.location);
        const std::string locale = read(readers_.locale);
        region_ = FanyImeIpc::ResolveTraditionalRegion(location, locale);
    });
    return region_;
}

FanyImeIpc::TraditionalRegion UserTraditionalRegion()
{
    return g_user_region.Get();
}

std::string ToSimplified(const std::string &text)
{
    return ConvertOrKeep(g_to_simplified, text);
}
} // namespace ChineseConverter
