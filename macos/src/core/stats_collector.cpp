#include "stats_collector.h"

#include <CoreFoundation/CoreFoundation.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <mutex>
#include <vector>

#include "tip_globals.h"
#include "ipc/inproc_transport.h"

namespace
{
void SaturatingIncrement(uint16_t &value)
{
    if (value != UINT16_MAX)
    {
        ++value;
    }
}

void SaturatingAdd(uint16_t &value, uint16_t count)
{
    if (static_cast<uint32_t>(value) + count > UINT16_MAX)
    {
        value = UINT16_MAX;
    }
    else
    {
        value = static_cast<uint16_t>(value + count);
    }
}

bool IsCjk(uint32_t codePoint)
{
    return (codePoint >= 0x4E00 && codePoint <= 0x9FFF) || (codePoint >= 0x3400 && codePoint <= 0x4DBF) ||
           (codePoint >= 0xF900 && codePoint <= 0xFAFF) || (codePoint >= 0x20000 && codePoint <= 0x2FA1F);
}

bool IsAsciiLetter(uint32_t codePoint)
{
    return (codePoint >= L'A' && codePoint <= L'Z') || (codePoint >= L'a' && codePoint <= L'z');
}

bool IsDigit(uint32_t codePoint)
{
    return (codePoint >= L'0' && codePoint <= L'9') || (codePoint >= 0xFF10 && codePoint <= 0xFF19);
}

bool IsHighSurrogate(uint32_t codeUnit)
{
    return codeUnit >= 0xD800 && codeUnit <= 0xDBFF;
}

bool IsLowSurrogate(uint32_t codeUnit)
{
    return codeUnit >= 0xDC00 && codeUnit <= 0xDFFF;
}

// GetStringTypeW(CT_CTYPE1) 的 C1_PUNCT | C1_SPACE。
bool IsPunctuationOrSpace(uint32_t codeUnit)
{
    static CFCharacterSetRef punctuation = CFCharacterSetGetPredefined(kCFCharacterSetPunctuation);
    static CFCharacterSetRef symbols = CFCharacterSetGetPredefined(kCFCharacterSetSymbol);
    static CFCharacterSetRef whitespace = CFCharacterSetGetPredefined(kCFCharacterSetWhitespaceAndNewline);
    const UniChar ch = static_cast<UniChar>(codeUnit);
    return CFCharacterSetIsCharacterMember(punctuation, ch) || CFCharacterSetIsCharacterMember(symbols, ch) ||
           CFCharacterSetIsCharacterMember(whitespace, ch);
}

std::mutex g_queueLock;
MsimeStats::StatsEventQueue g_queue;

// FILETIME：1601-01-01 起的 100ns（GetSystemTimeAsFileTime）。
uint64_t CurrentFileTimeUtc()
{
    constexpr uint64_t kUnixEpochAsFileTime = 116444736000000000ULL;
    const auto sinceUnix = std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
    return kUnixEpochAsFileTime + static_cast<uint64_t>(sinceUnix) * 10ULL;
}

// 参考实现 FlushStatisticsEvents：取一批、组帧、交给 server；交不出去的计入 dropped_count。
void FlushStatisticsEvents()
{
    FanyImeStatsEvent batch[MsimeStats::StatsEventQueue::kCapacity] = {};
    for (;;)
    {
        FanyImeStatsBatchHeader header;
        size_t batchCount = 0;
        {
            std::lock_guard lock(g_queueLock);
            batchCount = g_queue.PopBatch(batch, MsimeStats::StatsEventQueue::kCapacity);
            header.event_count = static_cast<uint32_t>(batchCount);
            header.payload_bytes = static_cast<uint32_t>(batchCount * sizeof(FanyImeStatsEvent));
            header.dropped_count = batchCount != 0 ? g_queue.TakeDroppedCount() : 0;
            header.source_process_id = static_cast<uint32_t>(getpid());
        }
        if (batchCount == 0)
        {
            return;
        }
        std::vector<uint8_t> frame(sizeof(header) + batchCount * sizeof(FanyImeStatsEvent));
        std::memcpy(frame.data(), &header, sizeof(header));
        std::memcpy(frame.data() + sizeof(header), batch, batchCount * sizeof(FanyImeStatsEvent));
        FanyImeInproc::SubmitStatsFrame(std::move(frame));
    }
}
} // namespace

namespace MsimeStats
{
uint32_t CharClassCounts::Total() const
{
    return static_cast<uint32_t>(cjk) + static_cast<uint32_t>(latin) + static_cast<uint32_t>(digit) +
           static_cast<uint32_t>(punct) + static_cast<uint32_t>(other);
}

void CharClassCounts::Add(const CharClassCounts &counts)
{
    SaturatingAdd(cjk, counts.cjk);
    SaturatingAdd(latin, counts.latin);
    SaturatingAdd(digit, counts.digit);
    SaturatingAdd(punct, counts.punct);
    SaturatingAdd(other, counts.other);
}

CharClassCounts ClassifyText(const wchar_t *text, size_t length)
{
    CharClassCounts counts;
    if (text == nullptr)
    {
        return counts;
    }

    for (size_t index = 0; index < length; ++index)
    {
        // macOS 的 wchar_t 是 32 位，std::wstring 里一般已是完整码点；仍按 UTF-16 代理对处理，
        // 兼容按码元逐个放进 wchar_t 的文本。
        const uint32_t codeUnit = static_cast<uint32_t>(text[index]);
        uint32_t codePoint = codeUnit;

        if (IsHighSurrogate(codeUnit))
        {
            if (index + 1 >= length)
            {
                SaturatingIncrement(counts.other);
                continue;
            }
            const uint32_t lowUnit = static_cast<uint32_t>(text[index + 1]);
            if (!IsLowSurrogate(lowUnit))
            {
                SaturatingIncrement(counts.other);
                continue;
            }
            codePoint = 0x10000 + ((codeUnit - 0xD800) << 10) + (lowUnit - 0xDC00);
            ++index;
        }
        else if (IsLowSurrogate(codeUnit))
        {
            SaturatingIncrement(counts.other);
            continue;
        }

        if (IsCjk(codePoint))
        {
            SaturatingIncrement(counts.cjk);
            continue;
        }
        if (IsAsciiLetter(codePoint))
        {
            SaturatingIncrement(counts.latin);
            continue;
        }
        if (IsDigit(codePoint))
        {
            SaturatingIncrement(counts.digit);
            continue;
        }
        if (codePoint > 0xFFFF)
        {
            SaturatingIncrement(counts.other);
            continue;
        }
        if (IsPunctuationOrSpace(codePoint))
        {
            SaturatingIncrement(counts.punct);
            continue;
        }
        SaturatingIncrement(counts.other);
    }

    return counts;
}

void QueueStatisticsEvent(const CharClassCounts &counts)
{
    if (counts.Total() == 0)
    {
        return;
    }
    if (!Global::StatisticsEnabled.load(std::memory_order_relaxed))
    {
        return;
    }

    FanyImeStatsEvent event{};
    event.timestamp_utc_ft = CurrentFileTimeUtc();
    event.cjk = counts.cjk;
    event.latin = counts.latin;
    event.digit = counts.digit;
    event.punct = counts.punct;
    event.other = counts.other;
    {
        std::lock_guard lock(g_queueLock);
        g_queue.Push(event);
    }
    // 参考实现把发送放到线程池里，免得宿主的上屏路径碰管道；进程内的 SubmitStatsFrame 只是校验后
    // 排进 server 的后台统计线程，直接在这里发即可。
    FlushStatisticsEvents();
}
} // namespace MsimeStats
