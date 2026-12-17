#pragma once

#include "engine/contracts/paging_helpcode.h"

namespace FanyImePagingHelpcode
{
struct GroupSetting
{
    unsigned bit;
    const char *key;
    const char *pagingPath;
    const wchar_t *label;
};

inline constexpr GroupSetting kSettings[] = {
    {kMinusEqual, "paging_helpcode_minus_equal", "general.paging_minus_equal", L"- / ="},
    {kCommaPeriod, "paging_helpcode_comma_period", "general.paging_comma_period", L", / ."},
    {kBrackets, "paging_helpcode_brackets", "general.paging_brackets", L"[ / ]"},
    {kTab, "paging_helpcode_tab", "general.paging_tab", L"Tab / Shift+Tab"},
    {kPageUpDown, "paging_helpcode_page_up_down", "general.paging_page_up_down", L"PageUp / PageDown"},
};
}
