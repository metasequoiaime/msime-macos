#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace msime::mac
{
// Call on the AppKit thread, with a normalized ASCII word.
std::vector<std::string> EnglishSpellingSuggestions(const std::string &word, std::size_t limit);
}
