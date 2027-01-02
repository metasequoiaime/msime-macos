// 按需下载的词库包：校验、合并进现有词库时保留用户数据、状态判断。下载本身不在这里测（要联网）。
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "platform/mac/crypto.h"
#include "src/settings/dictionary_packs.h"

#include <sqlite3.h>
#include <zlib.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
using dictionary_packs::Kind;
using dictionary_packs::Pack;

namespace
{
struct TempDirectory
{
    fs::path path = test::TempRoot() / (L"msime-词库包-" + std::to_wstring(getpid()));
    TempDirectory()
    {
        fs::remove_all(path);
        fs::create_directories(path / "data");
    }
    ~TempDirectory()
    {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

void Run(const fs::path &path, const std::string &sql)
{
    sqlite3 *db = nullptr;
    REQUIRE(sqlite3_open(path.c_str(), &db) == SQLITE_OK);
    REQUIRE(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(db);
}

// 单值查询；没有行时返回 "-"。
std::string Value(const fs::path &path, const std::string &sql)
{
    sqlite3 *db = nullptr;
    sqlite3_stmt *statement = nullptr;
    REQUIRE(sqlite3_open(path.c_str(), &db) == SQLITE_OK);
    REQUIRE(sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) == SQLITE_OK);
    std::string value = "-";
    if (sqlite3_step(statement) == SQLITE_ROW)
        value = reinterpret_cast<const char *>(sqlite3_column_text(statement, 0));
    sqlite3_finalize(statement);
    sqlite3_close(db);
    return value;
}

std::string Bytes(const fs::path &path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

struct Fixture
{
    std::string digest;
    Pack pack{};
    Fixture(Kind kind, const fs::path &source, const char *target = "")
    {
        const std::string bytes = Bytes(source);
        digest = msime::mac::crypto::ToHex(msime::mac::crypto::Sha256(bytes));
        pack = {"test", kind, "asset", target, 0, static_cast<long long>(bytes.size()), digest.c_str()};
    }
};

fs::path Gzip(const fs::path &source)
{
    const fs::path target = source.string() + ".gz";
    const std::string bytes = Bytes(source);
    const gzFile file = gzopen(target.c_str(), "wb");
    REQUIRE(gzwrite(file, bytes.data(), static_cast<unsigned>(bytes.size())) == static_cast<int>(bytes.size()));
    gzclose(file);
    return target;
}

bool NoLeftovers(const fs::path &data)
{
    for (const auto &entry : fs::directory_iterator(data))
        if (entry.path().filename().string().rfind(".dictionary-pack-", 0) == 0)
            return false;
    return true;
}
} // namespace

TEST_CASE(dictionary_pack_file_is_verified_before_it_replaces_anything)
{
    const TempDirectory temp;
    const fs::path data = temp.path / "data";
    const fs::path source = temp.path / "model";
    std::ofstream(source, std::ios::binary) << std::string(300000, 'x') << "词库";
    const Fixture fixture(Kind::File, source, "dict_japanese.dat");
    const fs::path target = data / "dict_japanese.dat";
    std::string error;

    // 内容不对、长度不对、截断的压缩包都拒绝，原有文件不动。
    std::ofstream(target) << "old";
    const fs::path wrong = temp.path / "wrong";
    std::ofstream(wrong, std::ios::binary) << std::string(300000, 'y') << "词库";
    REQUIRE(!dictionary_packs::Install(fixture.pack, wrong, data, error));
    std::ofstream(wrong, std::ios::binary) << Bytes(source) << "more";
    REQUIRE(!dictionary_packs::Install(fixture.pack, wrong, data, error));
    const std::string packed = Bytes(Gzip(source));
    std::ofstream(wrong, std::ios::binary) << packed.substr(0, packed.size() / 2);
    REQUIRE(!dictionary_packs::Install(fixture.pack, wrong, data, error));
    REQUIRE(!dictionary_packs::Install(fixture.pack, temp.path / "missing", data, error));
    REQUIRE(!error.empty());
    REQUIRE(Bytes(target) == "old");
    REQUIRE(NoLeftovers(data));

    // 压缩的和浏览器已经解压的都能导入。
    error.clear();
    REQUIRE(dictionary_packs::Install(fixture.pack, Gzip(source), data, error));
    REQUIRE(Bytes(target) == Bytes(source));
    fs::remove(target);
    REQUIRE(dictionary_packs::Install(fixture.pack, source, data, error));
    REQUIRE(Bytes(target) == Bytes(source));
    REQUIRE(fs::exists(source));
    REQUIRE(NoLeftovers(data));
}

TEST_CASE(wubi_pack_merges_into_existing_tables_and_keeps_user_edits)
{
    const TempDirectory temp;
    const fs::path data = temp.path / "data";
    const fs::path main = data / "msime.db";
    const fs::path journal = data / "msime_user.db";
    const fs::path source = temp.path / "wubi.db";
    std::string tables;
    for (const std::string table : {"wubi86", "wubi98", "wubixsj"})
        tables += "CREATE TABLE " + table + "(key TEXT NOT NULL,value TEXT NOT NULL,weight INTEGER NOT NULL);" +
                  "INSERT INTO " + table + " VALUES('ggll','一',20),('ggtt','五',20),('ggtt','吾',10);";
    Run(source, tables);
    // 老安装：只有 86 一张表，里面有用户加的词和改过的权重。
    Run(main, "CREATE TABLE wubi86(key TEXT NOT NULL,value TEXT NOT NULL,weight INTEGER NOT NULL DEFAULT 0,"
              "UNIQUE(key,value));INSERT INTO wubi86 VALUES('ggtt','吾',99),('zzzz','自造',5);");
    Run(data / "english.db", "SELECT 1");

    using user_dictionary::DictionaryKind;
    REQUIRE(user_dictionary::record_user_insert(journal.string(), DictionaryKind::Wubi, "zzzz", "自造", 5));
    REQUIRE(user_dictionary::delete_dictionary_candidate(main.string(), journal.string(), DictionaryKind::Wubi, "zzzz",
                                                         "自造"));
    Run(main, "INSERT INTO wubi86 VALUES('ggll','一',20)");
    REQUIRE(user_dictionary::delete_dictionary_candidate(main.string(), journal.string(), DictionaryKind::Wubi, "ggll",
                                                         "一"));

    const Fixture fixture(Kind::Wubi, source);
    std::string error;
    REQUIRE(dictionary_packs::Install(fixture.pack, Gzip(source), data, error));
    REQUIRE(Value(main, "SELECT weight FROM wubi86 WHERE value='吾'") == "99");
    REQUIRE(Value(main, "SELECT weight FROM wubi86 WHERE value='五'") == "20");
    // 用户删掉的出厂词不会随词库包回来。
    REQUIRE(Value(main, "SELECT weight FROM wubi86 WHERE value='一'") == "-");
    REQUIRE(Value(main, "SELECT count(*) FROM wubi98") == "3");
    REQUIRE(Value(main, "SELECT count(*) FROM wubixsj") == "3");
    // 重复导入结果不变。
    REQUIRE(dictionary_packs::Install(fixture.pack, source, data, error));
    REQUIRE(Value(main, "SELECT count(*) FROM wubi86") == "2");
    REQUIRE(NoLeftovers(data));
}

TEST_CASE(english_pack_updates_glosses_and_keeps_learned_words)
{
    const TempDirectory temp;
    const fs::path data = temp.path / "data";
    const fs::path english = data / "english.db";
    const fs::path source = temp.path / "english-pack.db";
    const std::string schema = "CREATE TABLE english_words(word TEXT COLLATE BINARY NOT NULL,display TEXT NOT NULL,"
                               "weight INTEGER NOT NULL DEFAULT 0,PRIMARY KEY(word,display)) WITHOUT ROWID;"
                               "CREATE TABLE en_zh_glosses(english TEXT PRIMARY KEY,chinese_gloss TEXT NOT NULL);"
                               "CREATE TABLE zh_en_glosses(chinese TEXT PRIMARY KEY,english_gloss TEXT NOT NULL);";
    Run(source, schema + "INSERT INTO english_words VALUES('hello','hello',100),('world','world',90);"
                         "INSERT INTO en_zh_glosses VALUES('hello','你好');"
                         "INSERT INTO zh_en_glosses VALUES('银牌','n. silver medal'),('天气','n. weather');");
    Run(english, schema + "INSERT INTO english_words VALUES('hello','hello',500),('msime','MSIME',7);"
                          "INSERT INTO zh_en_glosses VALUES('天气','weather'),('缓存','cache');");

    const Fixture fixture(Kind::English, source);
    std::string error;
    REQUIRE(dictionary_packs::Install(fixture.pack, source, data, error));
    REQUIRE(Value(english, "SELECT weight FROM english_words WHERE word='hello'") == "500");
    REQUIRE(Value(english, "SELECT weight FROM english_words WHERE word='msime'") == "7");
    REQUIRE(Value(english, "SELECT weight FROM english_words WHERE word='world'") == "90");
    REQUIRE(Value(english, "SELECT english_gloss FROM zh_en_glosses WHERE chinese='天气'") == "n. weather");
    REQUIRE(Value(english, "SELECT english_gloss FROM zh_en_glosses WHERE chinese='缓存'") == "cache");
    REQUIRE(Value(english, "SELECT english_gloss FROM zh_en_glosses WHERE chinese='银牌'") == "n. silver medal");

    // 还没有 english.db 时自己建。
    fs::remove(english);
    REQUIRE(dictionary_packs::Install(fixture.pack, source, data, error));
    REQUIRE(Value(english, "SELECT count(*) FROM english_words") == "2");
}
