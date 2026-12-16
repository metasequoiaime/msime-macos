#include "tip_log.h"

#include <spdlog/spdlog.h>

#include "platform/mac/string_convert.h"

void TipLogLine(const std::wstring &line)
{
    spdlog::info("[msime]: [tip] {}", msime::text::WideToUtf8(line));
}
