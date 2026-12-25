#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace japanese
{
// The shipped japanese_lexicon table, held in memory. It is small and read-only, and its codes
// mix cases, so the case-insensitive prefix lookup could not use an SQLite index: every key
// scanned the whole table.
class JapaneseLexicon
{
  public:
    struct Entry
    {
        std::string code;
        std::string value;
        std::int64_t weight = 0;
    };

    // Loads the table unless it already came from this very file. False when it cannot be read.
    bool Load(const std::string &db_path);

    // Entries spelled exactly `typed` or `reading`, plus those starting with `reading` or
    // 'q' + reading in any ASCII case. Exact spellings, with or without the 'q', come first,
    // then by weight. At least 64 entries are allowed, more when there are more exact ones.
    std::vector<const Entry *> Lookup(const std::string &typed, const std::string &reading) const;
    // Entries spelled exactly `typed` or `reading`, with or without a leading 'q', by weight.
    std::vector<const Entry *> Exact(std::string_view typed, std::string_view reading, std::size_t limit) const;

  private:
    struct Row
    {
        std::string folded; // code in lower case, the sort key
        Entry entry;
        std::size_t order = 0; // position in the table, breaks weight ties
    };

    void AppendPrefix(std::string_view prefix, std::vector<const Row *> &rows) const;
    void AppendExact(std::string_view code, std::vector<const Row *> &rows) const;

    struct FileIdentity
    {
        std::string path;
        std::filesystem::file_time_type modified{};
        std::uintmax_t size = 0;
        std::uint64_t file = 0;

        bool operator==(const FileIdentity &) const = default;
    };
    static bool Identify(const std::string &db_path, FileIdentity &identity);

    std::vector<Row> rows_;
    std::optional<FileIdentity> source_;
};
} // namespace japanese
