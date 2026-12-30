#pragma once

#include "engine/core/word_item.h"

#include <string>
#include <vector>

namespace FanyImeIpc
{
// emoji、颜文字、符号、日期时间的混输行只活在 ui.items 里，引擎重建时会丢掉它们。它们按整串查出，只在输入没变时
// 才带过去：调用方先用它们合进来时的输入核对，再按来源（各自的开关）挑出要带过重建的行。
// 带过去的每一项都清掉 attached_items：挂着的项是上一次展开时挂上的，不属于这一次重建。
template <typename KeepSource>
std::vector<WordItem> PreservedMixedRows(const std::vector<WordItem> &current, const std::string &rows_input,
                                         const std::string &input, KeepSource keep_source)
{
    std::vector<WordItem> preserved;
    if (input.empty() || rows_input != input)
        return preserved;
    for (const WordItem &item : current)
    {
        switch (item.source)
        {
        case CandidateSource::Emoji:
        case CandidateSource::Kaomoji:
        case CandidateSource::Symbol:
        case CandidateSource::DateTime:
            if (keep_source(item.source))
            {
                WordItem kept = item;
                kept.attached_items.clear();
                preserved.push_back(std::move(kept));
            }
            break;
        default:
            break;
        }
    }
    return preserved;
}
} // namespace FanyImeIpc
