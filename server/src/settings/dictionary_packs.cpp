#include "settings/dictionary_packs.h"

#include "config/ime_config.h"
#include "defines/defines.h"
#include "engine/core/data_path.h"
#include "engine/english/english_dictionary.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "platform/mac/aux_channel.h"
#include "platform/mac/crypto.h"
#include "platform/mac/file_dialog.h"
#include "utils/http_client.h"

#include <sqlite3.h>
#include <zlib.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

namespace fs = std::filesystem;

namespace dictionary_packs
{
namespace
{
constexpr char kReleaseTag[] = "dictionaries-v1";
constexpr char kReleaseBase[] = "https://github.com/metasequoiaime/msime-macos/releases/download/";
// 出厂英文词约 5.8 万、每版五笔都在十万行以上，用户自己加的词到不了这个数。
constexpr int kInstalledWordRows = 10000;
// 随旧安装包分发的英文词库只有三万多条中译英，词库包有九十多万条。
constexpr int kCurrentGlossRows = 500000;
constexpr const char *kWubiTables[] = {"wubi86", "wubi98", "wubixsj"};

struct Task
{
    std::string id;
    bool downloading = false;
    int progress = 0;
};

std::mutex g_mutex;
Task g_task; // id 为空表示没有任务
std::map<std::string, std::string> g_errors;
// 确认是最新的词库不会再变旧，不必每次拍快照都查库。键里带数据目录。
std::set<std::string> g_ready;

using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;

Database Open(const fs::path &path, int flags)
{
    sqlite3 *raw = nullptr;
    const int result = sqlite3_open_v2(path.c_str(), &raw, flags | SQLITE_OPEN_NOMUTEX, nullptr);
    Database database(raw, sqlite3_close);
    if (result != SQLITE_OK)
        database.reset();
    else
        sqlite3_busy_timeout(raw, 5000);
    return database;
}

bool Execute(sqlite3 *database, const std::string &sql)
{
    return sqlite3_exec(database, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
}

bool HasRows(sqlite3 *database, const char *table, int rows)
{
    const std::string sql = std::string("SELECT 1 FROM ") + table + " LIMIT 1 OFFSET " + std::to_string(rows - 1);
    sqlite3_stmt *statement = nullptr;
    const bool found = sqlite3_prepare_v2(database, sql.c_str(), -1, &statement, nullptr) == SQLITE_OK &&
                       sqlite3_step(statement) == SQLITE_ROW;
    sqlite3_finalize(statement);
    return found;
}

std::string ProbeState(const Pack &pack, const fs::path &data)
{
    std::error_code error;
    if (pack.kind == Kind::File)
        return fs::is_regular_file(data / pack.target, error) ? "ready" : "absent";

    const Database database =
        Open(data / (pack.kind == Kind::Wubi ? "msime.db" : "english.db"), SQLITE_OPEN_READONLY);
    if (!database)
        return "absent";
    if (pack.kind == Kind::Wubi)
        return std::all_of(std::begin(kWubiTables), std::end(kWubiTables),
                           [&](const char *table) { return HasRows(database.get(), table, kInstalledWordRows); })
                   ? "ready"
                   : "absent";
    if (!HasRows(database.get(), "english_words", kInstalledWordRows))
        return "absent";
    return HasRows(database.get(), "zh_en_glosses", kCurrentGlossRows) ? "ready" : "outdated";
}

std::string InstalledState(const Pack &pack)
{
    const fs::path data = metasequoia::data_directory();
    const std::string key = std::string(pack.id) + '\n' + data.string();
    {
        std::lock_guard lock(g_mutex);
        if (pack.kind != Kind::File && g_ready.count(key))
            return "ready";
    }
    const std::string state = ProbeState(pack, data);
    if (state == "ready")
    {
        std::lock_guard lock(g_mutex);
        g_ready.insert(key);
    }
    return state;
}

const Pack *Find(const std::string &id)
{
    const auto &packs = Catalog();
    const auto found = std::find_if(packs.begin(), packs.end(), [&](const Pack &pack) { return id == pack.id; });
    return found == packs.end() ? nullptr : &*found;
}

std::string UrlOf(const Pack &pack)
{
    return std::string(kReleaseBase) + kReleaseTag + "/" + pack.asset + ".gz";
}

// 临时文件放数据目录里，落位才能是同一卷上的原子 rename。
class WorkDirectory
{
  public:
    explicit WorkDirectory(const fs::path &data)
    {
        std::string pattern = (data / ".dictionary-pack-XXXXXX").string();
        if (mkdtemp(pattern.data()) != nullptr)
            path_ = pattern;
    }
    ~WorkDirectory()
    {
        std::error_code error;
        if (!path_.empty())
            fs::remove_all(path_, error);
    }
    WorkDirectory(const WorkDirectory &) = delete;
    WorkDirectory &operator=(const WorkDirectory &) = delete;

    const fs::path &path() const
    {
        return path_;
    }

  private:
    fs::path path_;
};

// gzread 遇到不是 gzip 的文件会原样读出，所以压缩和解压后的文件走同一条路。
bool Unpack(const Pack &pack, const fs::path &source, const fs::path &target, std::string &error)
{
    const std::unique_ptr<gzFile_s, decltype(&gzclose)> input(gzopen(source.c_str(), "rb"), gzclose);
    std::ofstream output(target, std::ios::binary | std::ios::trunc);
    if (!input || !output)
    {
        error = "无法读取词库文件";
        return false;
    }
    gzbuffer(input.get(), 1 << 18);
    msime::mac::crypto::Sha256Stream hash;
    std::vector<char> buffer(1 << 20);
    long long total = 0;
    int read = 0;
    while ((read = gzread(input.get(), buffer.data(), static_cast<unsigned>(buffer.size()))) > 0)
    {
        total += read;
        if (total > pack.size)
            break;
        hash.Update(buffer.data(), static_cast<std::size_t>(read));
        if (!output.write(buffer.data(), read))
        {
            error = "写入失败，请检查磁盘空间";
            return false;
        }
    }
    output.close();
    if (!output)
    {
        error = "写入失败，请检查磁盘空间";
        return false;
    }
    if (read != 0 || total != pack.size || msime::mac::crypto::ToHex(hash.Finish()) != pack.sha256)
    {
        error = "文件不完整，或不是这个词库";
        return false;
    }
    return true;
}

// 旧版安装留下的 msime.db 可能没有 98 和新世纪两张表。
std::string CreateWubiTableSql(const std::string &table)
{
    return "CREATE TABLE IF NOT EXISTS main." + table +
           "(key TEXT NOT NULL,value TEXT NOT NULL,weight INTEGER NOT NULL DEFAULT 0,UNIQUE(key,value));"
           "CREATE INDEX IF NOT EXISTS main.idx_" +
           table + "_key_weight ON " + table + "(key,weight DESC);";
}

bool Merge(const Pack &pack, const fs::path &source, const fs::path &data, std::string &error)
{
    const fs::path main_database = data / "msime.db";
    const fs::path english_database = data / "english.db";
    const bool wubi = pack.kind == Kind::Wubi;
    std::error_code file_error;
    if (wubi && !fs::is_regular_file(main_database, file_error))
    {
        error = "没有找到基础词库，请先运行一次输入法";
        return false;
    }
    if (!wubi && !EnglishDictionary::ensure_schema(english_database.string()))
    {
        error = "无法打开英文词库";
        return false;
    }

    const Database database = Open(wubi ? main_database : english_database, SQLITE_OPEN_READWRITE);
    const std::unique_ptr<char, decltype(&sqlite3_free)> attach(
        sqlite3_mprintf("ATTACH DATABASE %Q AS pack", source.c_str()), sqlite3_free);
    bool ok = database && attach && Execute(database.get(), "PRAGMA trusted_schema=OFF") &&
              Execute(database.get(), attach.get()) && Execute(database.get(), "BEGIN IMMEDIATE");
    if (wubi)
    {
        for (const std::string table : kWubiTables)
            ok = ok && Execute(database.get(), CreateWubiTableSql(table)) &&
                 Execute(database.get(), "INSERT OR IGNORE INTO main." + table +
                                             "(key,value,weight) SELECT key,value,weight FROM pack." + table);
    }
    else
    {
        // 已有的词留着学到的权重；释义以词库包为准，表里原有的只是出厂旧释义和云翻译的缓存。
        ok = ok &&
             Execute(database.get(), "INSERT OR IGNORE INTO main.english_words(word,display,weight) "
                                     "SELECT word,display,weight FROM pack.english_words") &&
             Execute(database.get(), "INSERT OR REPLACE INTO main.en_zh_glosses(english,chinese_gloss) "
                                     "SELECT english,chinese_gloss FROM pack.en_zh_glosses") &&
             Execute(database.get(), "INSERT OR REPLACE INTO main.zh_en_glosses(chinese,english_gloss) "
                                     "SELECT chinese,english_gloss FROM pack.zh_en_glosses");
    }
    // 中途返回时关闭连接会回滚整个事务。
    if (!ok || !Execute(database.get(), "COMMIT"))
    {
        error = std::string("写入词库失败：") + (database ? sqlite3_errmsg(database.get()) : "无法打开词库");
        return false;
    }

    // 刚并入的出厂行里可能有用户删掉的词，权重也可能被用户改过：按日志重新施加一遍。
    const fs::path journal = data / "msime_user.db";
    if (fs::is_regular_file(journal, file_error) && fs::is_regular_file(main_database, file_error) &&
        fs::is_regular_file(english_database, file_error))
    {
        const auto replayed =
            user_dictionary::replay(journal.string(), main_database.string(), english_database.string());
        if (replayed.failed || !replayed.error.empty())
        {
            error = "词库已导入，但恢复个人词条失败：" + replayed.error;
            return false;
        }
    }
    return true;
}

void Finish(const std::string &id, const std::string &error)
{
    {
        std::lock_guard lock(g_mutex);
        g_task = {};
        if (!error.empty())
            g_errors[id] = error;
    }
    // 输入法进程重新打开词库，不必重启。
    if (!PostImeServerWindowMessage(WM_CLS_DICT_CACHE, 0))
        (void)msime::mac::SendAuxMessage(L"ClearDictCache");
}

void InstallAndFinish(const Pack &pack, const fs::path &source, const fs::path &data)
{
    std::string error;
    (void)Install(pack, source, data, error);
    Finish(pack.id, error);
}

void Download(const Pack &pack)
{
    const fs::path data = metasequoia::data_directory();
    const WorkDirectory work(data);
    const fs::path file = work.path() / "download";
    std::ofstream output;
    if (!work.path().empty())
        output.open(file, std::ios::binary | std::ios::trunc);
    if (!output)
        return Finish(pack.id, "无法写入数据目录");

    HttpClient::Request request;
    request.url = UrlOf(pack);
    request.connect_timeout_ms = 30000;
    request.receive_timeout_ms = 30000;
    long long received = 0;
    bool write_failed = false;
    const auto response =
        HttpClient::PerformStreaming(request, [&](const char *bytes, std::size_t size, long long) {
            received += static_cast<long long>(size);
            if (received > pack.download_size)
                return false;
            if (!output.write(bytes, static_cast<std::streamsize>(size)))
            {
                write_failed = true;
                return false;
            }
            std::lock_guard lock(g_mutex);
            g_task.progress = static_cast<int>(received * 100 / pack.download_size);
            return true;
        });
    output.close();
    if (write_failed || !output)
        return Finish(pack.id, "写入失败，请检查磁盘空间");
    if (response.status != 0 && response.status != 200)
        return Finish(pack.id, "下载失败（HTTP " + std::to_string(response.status) + "）");
    if (!response.transport_ok || received != pack.download_size)
        return Finish(pack.id, "下载中断，请检查网络或代理后重试");
    {
        std::lock_guard lock(g_mutex);
        g_task.downloading = false;
    }
    InstallAndFinish(pack, file, data);
}

bool Claim(const Pack &pack, bool downloading)
{
    if (InstalledState(pack) == "ready")
        return false;
    std::lock_guard lock(g_mutex);
    if (!g_task.id.empty())
        return false;
    g_errors.erase(pack.id);
    g_task = {pack.id, downloading, 0};
    return true;
}
} // namespace

// 大小和 SHA-256 由 scripts/build-dictionary-packs.py packs 打印。
const std::vector<Pack> &Catalog()
{
    static const std::vector<Pack> packs = {
        {"english", Kind::English, "msime-dict-english.db", "", 18014147, 42598400,
         "62f2a59de89e577caa94849eee61e9baba315233042f240796c820bc0125c06e"},
        {"wubi", Kind::Wubi, "msime-dict-wubi.db", "", 20329771, 39055360,
         "d7e3eb7a1efb3cbbad6505409c8a26e9ee49b88f824765f3d031f6dd6d6b9b14"},
        {"japanese", Kind::File, "msime-dict-japanese.dat", "dict_japanese.dat", 19758695, 66538457,
         "8baafcfc3881d0280cdda8bda7cf3968d8f8fbc94243fea94847cff2b6e2cd66"},
        {"zhuyin", Kind::File, "msime-dict-zhuyin.db", "msime-zhuyin.db", 4207308, 16191488,
         "d6c1ceeb543869c41cd00c4ed6aea3fbe25c31f4bc3632751f5ce1e39529fc8b"},
    };
    return packs;
}

std::vector<Status> GetStatuses()
{
    std::vector<Status> statuses;
    for (const Pack &pack : Catalog())
    {
        Status status;
        status.id = pack.id;
        status.url = UrlOf(pack);
        status.download_size = pack.download_size;
        {
            std::lock_guard lock(g_mutex);
            if (g_task.id == pack.id)
            {
                // 合并时库被写锁占着，不去查它。
                status.state = g_task.downloading ? "downloading" : "importing";
                status.progress = g_task.progress;
                statuses.push_back(std::move(status));
                continue;
            }
            if (const auto found = g_errors.find(pack.id); found != g_errors.end())
                status.error = found->second;
        }
        const std::string installed = InstalledState(pack);
        status.outdated = installed == "outdated";
        status.state = status.error.empty() ? installed : "error";
        statuses.push_back(std::move(status));
    }
    return statuses;
}

bool StartDownload(const std::string &id)
{
    const Pack *pack = Find(id);
    if (pack == nullptr || !Claim(*pack, true))
        return false;
    std::thread([pack] { Download(*pack); }).detach();
    return true;
}

bool Import(const std::string &id, const fs::path &source)
{
    const Pack *pack = Find(id);
    if (pack == nullptr || !Claim(*pack, false))
        return false;
    std::thread([pack, source] { InstallAndFinish(*pack, source, metasequoia::data_directory()); }).detach();
    return true;
}

fs::path PromptForFile()
{
    return msime::mac::PromptOpenFile("选择下载好的词库文件", {"gz", "db", "dat"});
}

bool Install(const Pack &pack, const fs::path &source, const fs::path &data_directory, std::string &error)
{
    const WorkDirectory work(data_directory);
    if (work.path().empty())
    {
        error = "无法写入数据目录";
        return false;
    }
    const fs::path unpacked = work.path() / "unpacked";
    if (!Unpack(pack, source, unpacked, error))
        return false;
    if (pack.kind != Kind::File)
        return Merge(pack, unpacked, data_directory, error);
    std::error_code rename_error;
    fs::rename(unpacked, data_directory / pack.target, rename_error);
    if (rename_error)
        error = "无法写入数据目录";
    return !rename_error;
}
} // namespace dictionary_packs
