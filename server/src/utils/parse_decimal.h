#pragma once

#include <cmath>
#include <locale>
#include <sstream>
#include <string_view>

namespace msime
{
// Floating-point std::from_chars is unavailable before macOS 26. Use the
// classic decimal separator regardless of the user's language and region.
inline bool ParseDecimal(std::string_view text, double &value)
{
    if (text.empty() || text.front() == '+' || text.find_first_not_of("0123456789.-+eE") != text.npos)
        return false;
    std::istringstream input{std::string(text)};
    input.imbue(std::locale::classic());
    return (input >> std::noskipws >> value) && input.eof() && std::isfinite(value);
}
}
