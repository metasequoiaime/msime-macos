#include "japanese_lexicon.h"

#include "../core/data_path.h"

#include <algorithm>
#include <sqlite3.h>
#include <system_error>
#if !defined(_WIN32)
#include <sys/stat.h>
#endif
#include <utility>

namespace japanese
{
namespace
{
constexpr std::size_t kMinimumLookupLimit = 64;

// Same folding as SQLite's LIKE: ASCII letters only.
std::string Fold(std::string_view text)
{
    std::string folded(text);
    for (char &ch : folded)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    return folded;
}

std::string WithMarker(std::string_view code)
{
    return "q" + std::string(code);
}

template <typename Row> void SortUnique(std::vector<const Row *> &rows)
{
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
}

template <typename Row> bool HeavierRow(const Row *left, const Row *right)
{
    if (left->entry.weight != right->entry.weight)
        return left->entry.weight > right->entry.weight;
    return left->order < right->order;
}
} // namespace

bool JapaneseLexicon::Identify(const std::string &db_path, FileIdentity &identity)
{
    const auto path = metasequoia::path_from_utf8(db_path.c_str());
    std::error_code error;
    identity.path = db_path;
    identity.modified = std::filesystem::last_write_time(path, error);
    if (error)
        return false;
    identity.size = std::filesystem::file_size(path, error);
    if (error)
        return false;
#if !defined(_WIN32)
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0)
        return false;
    identity.file = static_cast<std::uint64_t>(st.st_ino);
#endif
    return true;
}

bool JapaneseLexicon::Load(const std::string &db_path)
{
    // Identify before reading: a file replaced meanwhile then looks changed on the next load.
    FileIdentity identity;
    const bool identified = Identify(db_path, identity);
    if (identified && source_ == identity)
        return true;
    rows_ = {};
    source_.reset();
    sqlite3 *db = nullptr;
    sqlite3_stmt *statement = nullptr;
    // Nothing is written, but a read-only connection cannot open a WAL database whose -shm and -wal
    // files do not exist yet. SQLite falls back to read-only by itself when the file is protected.
    int status = sqlite3_open_v2(db_path.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX, nullptr);
    // Another connection opening or closing the same WAL database can hold it exclusively for a moment.
    if (status == SQLITE_OK)
        sqlite3_busy_timeout(db, 1000);
    if (status == SQLITE_OK)
        status = sqlite3_prepare_v2(db, "SELECT code, value, weight FROM japanese_lexicon ORDER BY rowid", -1,
                                    &statement, nullptr);
    if (status == SQLITE_OK)
    {
        while ((status = sqlite3_step(statement)) == SQLITE_ROW)
        {
            const auto *code = reinterpret_cast<const char *>(sqlite3_column_text(statement, 0));
            const auto *value = reinterpret_cast<const char *>(sqlite3_column_text(statement, 1));
            if (code && value)
                rows_.push_back({Fold(code), {code, value, sqlite3_column_int64(statement, 2)}, rows_.size()});
        }
    }
    sqlite3_finalize(statement);
    sqlite3_close(db);
    if (status != SQLITE_DONE)
    {
        rows_ = {};
        return false;
    }
    std::sort(rows_.begin(), rows_.end(), [](const Row &left, const Row &right) {
        return left.folded != right.folded ? left.folded < right.folded : left.order < right.order;
    });
    if (identified)
        source_ = std::move(identity);
    return true;
}

void JapaneseLexicon::AppendPrefix(std::string_view prefix, std::vector<const Row *> &rows) const
{
    const std::string folded = Fold(prefix);
    for (auto it = std::lower_bound(rows_.begin(), rows_.end(), folded,
                                    [](const Row &row, const std::string &key) { return row.folded < key; });
         it != rows_.end() && it->folded.compare(0, folded.size(), folded) == 0; ++it)
        rows.push_back(&*it);
}

void JapaneseLexicon::AppendExact(std::string_view code, std::vector<const Row *> &rows) const
{
    const std::string folded = Fold(code);
    for (auto it = std::lower_bound(rows_.begin(), rows_.end(), folded,
                                    [](const Row &row, const std::string &key) { return row.folded < key; });
         it != rows_.end() && it->folded == folded; ++it)
        if (it->entry.code == code)
            rows.push_back(&*it);
}

std::vector<const JapaneseLexicon::Entry *> JapaneseLexicon::Lookup(const std::string &typed,
                                                                    const std::string &reading) const
{
    std::vector<const Row *> exact;
    for (const auto &code : {typed, reading, WithMarker(typed), WithMarker(reading)})
        AppendExact(code, exact);
    SortUnique(exact);

    std::vector<const Row *> rows;
    AppendExact(typed, rows);
    AppendPrefix(reading, rows);
    AppendPrefix(WithMarker(reading), rows);
    SortUnique(rows);

    const std::size_t count = (std::min)(rows.size(), (std::max)(kMinimumLookupLimit, exact.size()));
    std::partial_sort(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(count), rows.end(),
                      [&](const Row *left, const Row *right) {
                          const bool left_exact = std::binary_search(exact.begin(), exact.end(), left);
                          const bool right_exact = std::binary_search(exact.begin(), exact.end(), right);
                          return left_exact != right_exact ? left_exact : HeavierRow(left, right);
                      });
    std::vector<const Entry *> entries;
    entries.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        entries.push_back(&rows[i]->entry);
    return entries;
}

std::vector<const JapaneseLexicon::Entry *> JapaneseLexicon::Exact(std::string_view typed, std::string_view reading,
                                                                   std::size_t limit) const
{
    std::vector<const Row *> rows;
    for (const auto &code : {std::string(typed), std::string(reading), WithMarker(typed), WithMarker(reading)})
        AppendExact(code, rows);
    SortUnique(rows);
    std::sort(rows.begin(), rows.end(), HeavierRow<Row>);
    std::vector<const Entry *> entries;
    for (std::size_t i = 0; i < rows.size() && i < limit; ++i)
        entries.push_back(&rows[i]->entry);
    return entries;
}
} // namespace japanese
