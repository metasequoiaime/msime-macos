#include "app/app_data.h"

#include <filesystem>
#include <system_error>
#include <string_view>

#include <spdlog/spdlog.h>

#include "engine/core/data_path.h"
#include "platform/mac/app_paths.h"

namespace fs = std::filesystem;

namespace AppData
{
namespace
{
void CopyTree(const fs::path &from, const fs::path &to, bool overwrite)
{
    std::error_code ec;
    if (fs::is_directory(from, ec))
    {
        fs::create_directories(to, ec);
        for (const auto &entry : fs::directory_iterator(from, ec))
        {
            CopyTree(entry.path(), to / entry.path().filename(), overwrite);
        }
        return;
    }
    if (!overwrite && fs::exists(to, ec))
        return;
    fs::create_directories(to.parent_path(), ec);
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    if (ec)
        spdlog::warn("[msime]: [app] copy {} -> {} failed: {}", from.string(), to.string(), ec.message());
}
} // namespace

void InstallBundledAppData()
{
    const fs::path resources = msime::mac::ResourceDirectory();
    const fs::path data = metasequoia::data_directory();
    std::error_code ec;
    fs::create_directories(data, ec);
    const fs::path appData = resources / "app_data";
    if (fs::is_directory(appData, ec))
    {
        for (const auto &entry : fs::directory_iterator(appData, ec))
        {
            const std::string name = entry.path().filename().string();
            if (name == "config.toml" || name == "config.base.toml")
                continue;
            CopyTree(entry.path(), data / name, true);
        }
        const fs::path templ = appData / "config.default.toml";
        if (fs::exists(templ, ec) && !fs::exists(data / "config.toml", ec))
            fs::copy_file(templ, data / "config.toml", ec);
    }
    // Seed each missing dictionary exactly once. Never replace learned rows or an
    // existing installation's manifest with a different factory revision.
    const fs::path dictionaries = resources / "dictionaries";
    if (fs::is_directory(dictionaries, ec))
    {
        const bool fresh = !fs::exists(data / "msime.db", ec);
        for (const char *name : {"english.db", "others.db", "dict_japanese.dat", "msime-zhuyin.db", "msime.db",
                                 "dictionary-manifest.json"})
        {
            if (!fresh && std::string_view(name) == "dictionary-manifest.json")
                continue;
            const auto destination = data / name;
            if (fs::exists(destination, ec))
                continue;
            const auto staged = data / (std::string(name) + ".installing");
            fs::copy_file(dictionaries / name, staged, fs::copy_options::overwrite_existing, ec);
            if (!ec)
                fs::create_hard_link(staged, destination, ec);
            if (ec)
                spdlog::warn("[msime]: [app] cannot seed {}: {}", name, ec.message());
            fs::remove(staged, ec);
        }
    }
    const fs::path skins = resources / "skins";
    if (fs::is_directory(skins, ec))
    {
        for (const auto &entry : fs::directory_iterator(skins, ec))
        {
            const std::string name = entry.path().filename().string();
            if (!entry.is_directory())
                continue;
            if (name == "default")
                CopyTree(entry.path(), data / "skins" / name, true);
            else if (!fs::exists(data / "skins" / name, ec))
                CopyTree(entry.path(), data / "skins" / name, false);
        }
    }
    spdlog::info("[msime]: [app] bundled app data installed into {}", data.string());
}

bool CheckDictionaries()
{
    const fs::path data = metasequoia::data_directory();
    bool complete = true;
    for (const char *name : {"msime.db", "english.db", "others.db", "dict_japanese.dat"})
    {
        std::error_code ec;
        if (!fs::exists(data / name, ec))
        {
            complete = false;
            spdlog::error("[msime]: [app] dictionary missing: {} -- run scripts/fetch-dictionaries.sh "
                          "(downloads the release pinned in product-lock.json)",
                          (data / name).string());
        }
    }
    if (complete)
        spdlog::info("[msime]: [app] dictionaries present in {}", data.string());
    return complete;
}
} // namespace AppData
