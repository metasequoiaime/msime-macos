#pragma once

// 参考实现 windows/src/Statistics/{char_classify,stats_collector,stats_passthrough}.h 的移植。
// 分类在前端进行，只有各类字符的计数离开前端（隐私承诺不变）。参考实现把一批事件写进统计管道；
// macOS 上前端与 server 在同一个进程里，同样的线格式帧交给 FanyImeInproc::SubmitStatsFrame
// （server 侧接到 MsimeStats::SubmitStatsFrame，校验与汇总逻辑不变）。

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "engine/contracts/windows_ipc.h"

namespace MsimeStats
{
struct CharClassCounts
{
    uint16_t cjk = 0;
    uint16_t latin = 0;
    uint16_t digit = 0;
    uint16_t punct = 0;
    uint16_t other = 0;

    uint32_t Total() const;
    void Add(const CharClassCounts &counts);
};

// 文本按五类计数（macOS 的 std::wstring 存码点；落单的 UTF-16 代理码元算 other，成对的算一个字符）。
// 标点与空白的判定：参考实现用 GetStringTypeW 的 C1_PUNCT | C1_SPACE；这里用 CoreFoundation 的
// 标点、符号与空白字符集（C1_PUNCT 同样包含 + $ ^ 这类符号）。
CharClassCounts ClassifyText(const wchar_t *text, size_t length);

class StatsEventQueue
{
  public:
    static constexpr size_t kCapacity = 256;

    bool Push(const FanyImeStatsEvent &event);
    size_t PopBatch(FanyImeStatsEvent *out, size_t maxCount);
    uint32_t TakeDroppedCount();
    void AddDroppedCount(uint32_t count);
    size_t Size() const
    {
        return _count;
    }

  private:
    FanyImeStatsEvent _events[kCapacity] = {};
    size_t _head = 0;
    size_t _count = 0;
    uint32_t _droppedCount = 0;
};

// 上屏路径调用：没有字符的事件忽略；统计开关关着时什么都不做。
void QueueStatisticsEvent(const CharClassCounts &counts);

inline bool ShouldCountPassthroughChar(wchar_t wch, bool eaten, bool selfGenerated, bool keyboardDisabled,
                                       bool ctrlDown, bool altDown, bool winDown)
{
    return !eaten && !selfGenerated && !keyboardDisabled && !ctrlDown && !altDown && !winDown && wch >= 0x20 &&
           wch != 0x7F;
}
} // namespace MsimeStats

inline bool MsimeStats::StatsEventQueue::Push(const FanyImeStatsEvent &event)
{
    if (_count == kCapacity)
    {
        _events[_head] = event;
        _head = (_head + 1) % kCapacity;
        AddDroppedCount(1);
        return false;
    }
    _events[(_head + _count) % kCapacity] = event;
    ++_count;
    return true;
}

inline size_t MsimeStats::StatsEventQueue::PopBatch(FanyImeStatsEvent *out, size_t maxCount)
{
    if (out == nullptr)
    {
        return 0;
    }
    const size_t taken = (std::min)(maxCount, _count);
    for (size_t index = 0; index < taken; ++index)
    {
        out[index] = _events[(_head + index) % kCapacity];
    }
    _head = (_head + taken) % kCapacity;
    _count -= taken;
    return taken;
}

inline uint32_t MsimeStats::StatsEventQueue::TakeDroppedCount()
{
    const uint32_t dropped = _droppedCount;
    _droppedCount = 0;
    return dropped;
}

inline void MsimeStats::StatsEventQueue::AddDroppedCount(uint32_t count)
{
    const uint64_t sum = static_cast<uint64_t>(_droppedCount) + count;
    _droppedCount = sum > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(sum);
}
