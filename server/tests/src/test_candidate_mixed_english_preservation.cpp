#include "ipc/candidate_mixed_english_preservation.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <vector>

namespace
{
WordItem EnglishWord(std::string word)
{
    WordItem item;
    item.word = word;
    item.pinyin = word;
    item.source = CandidateSource::EnglishDictionary;
    return item;
}

WordItem ChineseWord(std::string word)
{
    WordItem item;
    item.word = std::move(word);
    item.source = CandidateSource::Database;
    return item;
}

std::vector<std::string> Words(const std::vector<WordItem> &items)
{
    std::vector<std::string> words;
    for (const auto &item : items)
        words.push_back(item.word);
    return words;
}
} // namespace

TEST_CASE(mixed_rows_preservation_keeps_rows_merged_for_same_input)
{
    WordItem degree = ChineseWord("°");
    degree.source = CandidateSource::Symbol;
    WordItem emoji = ChineseWord("🙂");
    emoji.source = CandidateSource::Emoji;
    const std::vector<WordItem> current{ChineseWord("度"), EnglishWord("du"), degree, emoji};
    const auto keep_all = [](CandidateSource) { return true; };
    const auto symbols_only = [](CandidateSource source) { return source == CandidateSource::Symbol; };

    const std::vector<std::string> both{"°", "🙂"};
    const std::vector<std::string> symbol{"°"};
    REQUIRE(Words(FanyImeIpc::PreservedMixedRows(current, "du", "du", keep_all)) == both);
    REQUIRE(Words(FanyImeIpc::PreservedMixedRows(current, "du", "du", symbols_only)) == symbol);
    // 行是为别的输入查出来的：一行都不带。
    REQUIRE(FanyImeIpc::PreservedMixedRows(current, "d", "du", keep_all).empty());
    REQUIRE(FanyImeIpc::PreservedMixedRows(current, "", "", keep_all).empty());
}

TEST_CASE(mixed_rows_preservation_carries_no_hung_items_of_the_rows_it_keeps)
{
    WordItem hung_yu = ChineseWord("馀");
    hung_yu.pinyin = "yu";
    WordItem emoji = ChineseWord("🙂");
    emoji.source = CandidateSource::Emoji;
    emoji.attached_items.push_back(hung_yu);
    const std::vector<WordItem> rows_current{ChineseWord("度"), emoji};
    const auto rows = FanyImeIpc::PreservedMixedRows(rows_current, "du", "du", [](CandidateSource) { return true; });
    REQUIRE_EQ(Words(rows), (std::vector<std::string>{"🙂"}));
    REQUIRE(rows[0].attached_items.empty());
}
