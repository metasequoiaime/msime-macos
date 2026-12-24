#include "app/app_data.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>
#include <system_error>
#include <string_view>

#include <memory>
#include <sqlite3.h>
#include <spdlog/spdlog.h>

#include "engine/core/data_path.h"
#include "platform/mac/app_paths.h"

namespace fs = std::filesystem;

namespace AppData
{
namespace
{
// Older installations keep learned weights in msime.db. Add only missing tables,
// in one transaction, so an interrupted first launch can retry safely.
bool InstallWubiTables(const fs::path &main, const fs::path &seed)
{
    sqlite3 *raw = nullptr;
    const int rc = sqlite3_open_v2(main.c_str(), &raw, SQLITE_OPEN_READWRITE, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    if (rc != SQLITE_OK)
        return false;
    sqlite3_busy_timeout(raw, 2000);
    auto exists = [raw](const char *table) {
        return sqlite3_table_column_metadata(raw, "main", table, "weight", nullptr, nullptr, nullptr, nullptr, nullptr) == SQLITE_OK;
    };
    if (exists("wubi98") && exists("wubixsj"))
        return true;
    auto exec = [raw](const std::string &sql) { return sqlite3_exec(raw, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK; };
    std::unique_ptr<char, decltype(&sqlite3_free)> attach(sqlite3_mprintf("ATTACH DATABASE %Q AS factory", seed.c_str()), sqlite3_free);
    if (!attach || !exec("PRAGMA trusted_schema=OFF") || !exec(attach.get()) || !exec("BEGIN IMMEDIATE"))
        return false;
    for (const char *name : {"wubi98", "wubixsj"})
    {
        if (exists(name))
            continue;
        const std::string table(name);
        if (!exec("CREATE TABLE main." + table + "(key TEXT NOT NULL,value TEXT NOT NULL,weight INTEGER NOT NULL DEFAULT 0,UNIQUE(key,value))") ||
            !exec("INSERT INTO main." + table + " SELECT key,value,weight FROM factory." + table) || !sqlite3_changes(raw) ||
            !exec("CREATE INDEX main.idx_" + table + "_key_weight ON " + table + "(key,weight DESC)"))
            return false; // closing the connection rolls back both tables
    }
    return exec("COMMIT");
}

bool CountTableRows(sqlite3 *db, const char *schema, const char *table, sqlite3_int64 &rows)
{
    std::string sql = "SELECT COUNT(*) FROM ";
    if (schema != nullptr && schema[0] != '\0')
    {
        sql += schema;
        sql += ".";
    }
    sql += table;
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
    {
        return false;
    }
    const bool ok = sqlite3_step(statement) == SQLITE_ROW;
    if (ok)
    {
        rows = sqlite3_column_int64(statement, 0);
    }
    sqlite3_finalize(statement);
    return ok;
}

// Existing installations may still have the release others.db without the symbol tables (or with the
// older panel subset). Copy the bundled symbol_catalog / symbol_code tables into the user database in
// place so S mode, symbol mixed input and the full symbol panel start working after an upgrade.
bool UpgradeOthersSymbolTables(const fs::path &others, const fs::path &seed)
{
    sqlite3 *raw = nullptr;
    if (sqlite3_open_v2(others.c_str(), &raw, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK)
    {
        if (raw != nullptr)
        {
            sqlite3_close(raw);
        }
        return false;
    }
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    sqlite3_busy_timeout(raw, 2000);

    sqlite3 *rawSeed = nullptr;
    if (sqlite3_open_v2(seed.c_str(), &rawSeed, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK)
    {
        if (rawSeed != nullptr)
        {
            sqlite3_close(rawSeed);
        }
        return false;
    }
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> factory(rawSeed, sqlite3_close);

    sqlite3_int64 seedCatalog = 0;
    sqlite3_int64 seedCodes = 0;
    if (!CountTableRows(factory.get(), "main", "symbol_catalog", seedCatalog) ||
        !CountTableRows(factory.get(), "main", "symbol_code", seedCodes) || seedCatalog <= 0 || seedCodes <= 0)
    {
        return true; // 随包词库还没有符号表（旧构建），无须升级
    }
    sqlite3_int64 currentCatalog = 0;
    sqlite3_int64 currentCodes = 0;
    const bool hasCatalog = CountTableRows(db.get(), "main", "symbol_catalog", currentCatalog);
    const bool hasCodes = CountTableRows(db.get(), "main", "symbol_code", currentCodes);
    if (hasCatalog && hasCodes && currentCatalog == seedCatalog && currentCodes == seedCodes)
    {
        return true;
    }

    auto exec = [raw](const char *sql) { return sqlite3_exec(raw, sql, nullptr, nullptr, nullptr) == SQLITE_OK; };
    std::unique_ptr<char, decltype(&sqlite3_free)> attach(sqlite3_mprintf("ATTACH DATABASE %Q AS factory", seed.c_str()),
                                                          sqlite3_free);
    if (!attach || !exec("PRAGMA trusted_schema=OFF") || !exec(attach.get()) || !exec("BEGIN IMMEDIATE"))
    {
        return false;
    }
    const char *copySql =
        "DROP TABLE IF EXISTS main.symbol_catalog;"
        "DROP TABLE IF EXISTS main.symbol_code;"
        "CREATE TABLE main.symbol_catalog ("
        "symbol TEXT NOT NULL, category TEXT NOT NULL, parent_category TEXT NOT NULL, sort_order INTEGER NOT NULL, "
        "keywords TEXT NOT NULL, PRIMARY KEY (symbol, category)) WITHOUT ROWID;"
        "CREATE INDEX main.idx_symbol_catalog_parent_order ON symbol_catalog(parent_category, sort_order);"
        "INSERT INTO main.symbol_catalog (symbol, category, parent_category, sort_order, keywords) "
        "SELECT symbol, category, parent_category, sort_order, keywords FROM factory.symbol_catalog;"
        "CREATE TABLE main.symbol_code ("
        "code TEXT NOT NULL, symbol TEXT NOT NULL, sort_order INTEGER NOT NULL, mixed INTEGER NOT NULL, "
        "PRIMARY KEY (code, symbol)) WITHOUT ROWID;"
        "INSERT INTO main.symbol_code (code, symbol, sort_order, mixed) "
        "SELECT code, symbol, sort_order, mixed FROM factory.symbol_code;";
    if (!exec(copySql))
    {
        exec("ROLLBACK");
        return false;
    }
    sqlite3_int64 ignored = 0;
    if (CountTableRows(db.get(), "main", "sqlite_stat1", ignored))
    {
        (void)exec("DELETE FROM main.sqlite_stat1 WHERE tbl IN ('symbol_catalog', 'symbol_code', "
                   "'idx_symbol_catalog_parent_order')");
    }
    if (!exec("COMMIT"))
    {
        exec("ROLLBACK");
        return false;
    }
    return true;
}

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

// 随包外部皮肤的升级规则同 Windows 安装器：内容和随包的一模一样就不动，否则把用户机器上的
// 同名目录改名成 <id>.bak（已有就 <id>.2.bak、<id>.3.bak……，不覆盖旧备份），再复制新版本。
std::vector<fs::path> TreeFiles(const fs::path &root)
{
    std::vector<fs::path> files;
    std::error_code ec;
    if (!fs::is_directory(root, ec))
        return files;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec))
    {
        if (it->is_regular_file(ec))
            files.push_back(fs::relative(it->path(), root, ec));
    }
    std::sort(files.begin(), files.end());
    return files;
}

bool SameFileBytes(const fs::path &left, const fs::path &right)
{
    std::error_code ec;
    if (fs::file_size(left, ec) != fs::file_size(right, ec) || ec)
        return false;
    std::ifstream a(left, std::ios::binary);
    std::ifstream b(right, std::ios::binary);
    if (!a || !b)
        return false;
    char bufferA[8192];
    char bufferB[8192];
    while (a && b)
    {
        a.read(bufferA, sizeof(bufferA));
        b.read(bufferB, sizeof(bufferB));
        const std::streamsize readA = a.gcount();
        const std::streamsize readB = b.gcount();
        if (readA != readB || std::memcmp(bufferA, bufferB, static_cast<size_t>(readA)) != 0)
            return false;
    }
    return true;
}

bool TreesEqual(const fs::path &left, const fs::path &right)
{
    const std::vector<fs::path> leftFiles = TreeFiles(left);
    const std::vector<fs::path> rightFiles = TreeFiles(right);
    if (leftFiles != rightFiles)
        return false;
    for (const fs::path &relative : leftFiles)
    {
        if (!SameFileBytes(left / relative, right / relative))
            return false;
    }
    return true;
}

bool IsUnverifiedDemoSkin(const fs::path &directory)
{
    std::ifstream manifest(directory / L"skin.toml", std::ios::binary);
    if (!manifest)
        return false;
    std::string text((std::istreambuf_iterator<char>(manifest)), std::istreambuf_iterator<char>());
    return text.find("assets = \"UNVERIFIED") != std::string::npos;
}

// 标识当前安装的这一份 app：重装或升级后可执行文件的时间或大小会变。
std::string InstalledBuildStamp()
{
    std::error_code ec;
    const fs::path executable = msime::mac::ExecutablePath();
    const auto time = fs::last_write_time(executable, ec);
    if (ec)
        return {};
    const auto size = fs::file_size(executable, ec);
    return ec ? std::string() : std::to_string(static_cast<long long>(
                                            std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count())) + ":" + std::to_string(size);
}

void InstallBundledSkin(const fs::path &source, const fs::path &skinsRoot)
{
    const std::string name = source.filename().string();
    const fs::path destination = skinsRoot / source.filename();
    std::error_code ec;
    if (name == "default")
    {
        CopyTree(source, destination, true);
        return;
    }
    if (IsUnverifiedDemoSkin(source))
        return;
    if (!fs::exists(destination, ec))
    {
        CopyTree(source, destination, false);
        return;
    }
    if (TreesEqual(source, destination))
        return;
    fs::path backup = skinsRoot / (source.filename().wstring() + L".bak");
    for (int suffix = 2; fs::exists(backup, ec) || fs::is_symlink(fs::symlink_status(backup, ec)); ++suffix)
    {
        backup = skinsRoot / (source.filename().wstring() + L"." + std::to_wstring(suffix) + L".bak");
    }
    fs::rename(destination, backup, ec);
    if (ec)
    {
        spdlog::warn("[msime]: [app] cannot back up bundled skin {} to {}: {}", destination.string(), backup.string(),
                     ec.message());
        return;
    }
    spdlog::info("[msime]: [app] backed up changed bundled skin {} to {}", destination.string(), backup.string());
    CopyTree(source, destination, false);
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
        const auto seed = dictionaries / "wubi-extra.db";
        if (fs::is_regular_file(seed, ec) && !InstallWubiTables(data / "msime.db", seed))
            spdlog::warn("[msime]: [app] could not install additional Wubi tables, will retry on next launch");
    }
    const fs::path others = data / "others.db";
    const fs::path seedOthers = dictionaries / "others.db";
    std::error_code upgradeEc;
    if (fs::exists(others, upgradeEc) && fs::exists(seedOthers, upgradeEc) &&
        !UpgradeOthersSymbolTables(others, seedOthers))
    {
        spdlog::warn("[msime]: [app] could not upgrade symbol tables in {}", others.string());
    }
    const fs::path skins = resources / "skins";
    // 皮肤的备份替换规则对应 Windows 安装器，只该在安装或升级后执行一次。每次启动都执行，会把用户改过的随包皮肤
    // 反复改名成 .bak，删掉的皮肤也会再冒出来。default 皮肤不受此限。
    const fs::path stampPath = data / ".bundled-skins";
    const std::string stamp = InstalledBuildStamp();
    std::string installedStamp;
    std::getline(std::ifstream(stampPath), installedStamp);
    const bool skinsCurrent = !stamp.empty() && installedStamp == stamp;
    if (fs::is_directory(skins, ec))
    {
        for (const auto &entry : fs::directory_iterator(skins, ec))
        {
            if (!entry.is_directory())
                continue;
            if (skinsCurrent && entry.path().filename() != "default")
                continue;
            InstallBundledSkin(entry.path(), data / "skins");
        }
        if (!skinsCurrent && !stamp.empty())
            std::ofstream(stampPath, std::ios::trunc) << stamp << '\n';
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
