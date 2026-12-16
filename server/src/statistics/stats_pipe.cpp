#include "statistics/stats_pipe.h"

#include "config/ime_config.h"
#include "engine/contracts/windows_ipc.h"
#include "log/candidate_diag_log.h"
#include "statistics/stats_aggregate.h"
#include "statistics/stats_candidate_capture.h"
#include "statistics/stats_frames.h"
#include "statistics/stats_store.h"
#include "utils/common_utils.h"
#include "utils/serial_task_runner.h"

#include <Windows.h>
#include <bsm/audit.h>
#include <unistd.h>
#include <chrono>
#include <filesystem>
#include <memory>
#include <vector>

namespace MsimeStats
{
namespace
{
// Opened lazily via EnsureStatsStoreOpen (stats_candidate_capture.cpp) on the
// first valid frame received while recording is enabled. With the switch off
// no database file is ever created, which is the observable half of the
// privacy contract. The candidate capture path on the selection thread shares
// the same handle.
// The stream is global across host processes: typing continuously in two
// applications counts as continuous activity, matching the standalone tool.
Accumulator g_stats_accumulator;

// 原来的管道监听线程：帧按到达顺序逐个处理，累加器只在这条线程上碰。
SerialTaskRunner &StatsRunner()
{
    static SerialTaskRunner *runner = new SerialTaskRunner(true);
    return *runner;
}

// The config reader already falls back to forever for a missing or invalid
// value; this repeats the fallback so a hand-edited file can never arm a
// cleanup with an unintended policy.
Retention ConfiguredRetention()
{
    Retention retention = Retention::Forever;
    if (!ParseRetention(GetConfiguredStatisticsRetention(), retention))
    {
        retention = Retention::Forever;
    }
    return retention;
}

// Runs at most once per local day, after a successful write. The once-per-day
// marker keeps the cost to one extra meta read per frame and zero deletes on
// every day but the first one; a failure only logs, leaving the marker stale
// so the next frame retries.
void RunRetentionAfterWrite(Store &store)
{
    SYSTEMTIME now{};
    GetLocalTime(&now);
    RetentionOutcome outcome;
    std::string error;
    if (!RunDailyRetention(store, ConfiguredRetention(), DayKeyOf(now.wYear, now.wMonth, now.wDay), outcome, error))
    {
        DIAG_LOGF(L"stats: retention cleanup failed: {}", string_to_wstring(error));
    }
}

void ProcessStatsEvents(const std::vector<FanyImeStatsEvent> &events, uint32_t dropped_count)
{
    // The switch can be flipped from the settings page at any time. Reloading
    // per frame matches the other pipe threads and bounds the delay to one
    // frame; a discarded frame never reaches the database.
    ReloadImeConfigIfChanged();
    if (!GetConfiguredStatisticsEnabled())
    {
        return;
    }

    if (dropped_count != 0)
    {
        // Loss happened inside the front end and cannot be attributed to a calendar
        // day, so it is only reported. There is no text in this message.
        DIAG_LOGF(L"stats: frame from pid {} reports {} dropped events", GetCurrentProcessId(), dropped_count);
    }

    if (events.empty())
    {
        return;
    }
    Store *store = EnsureStatsStoreOpen();
    if (store == nullptr)
    {
        return;
    }
    const Batch batch = g_stats_accumulator.Add(events);
    if (batch.Empty())
    {
        return;
    }
    std::string error_message;
    if (!store->Upsert(batch, error_message))
    {
        DIAG_LOGF(L"stats: failed to persist a batch: {}", string_to_wstring(error_message));
        return;
    }
    RunRetentionAfterWrite(*store);
}
} // namespace

uint32_t CurrentStatsSessionId()
{
    auditinfo_addr_t info{};
    if (getaudit_addr(&info, sizeof(info)) != 0)
    {
        return 0;
    }
    return static_cast<uint32_t>(info.ai_asid);
}

bool SubmitStatsFrame(const uint8_t *data, size_t size)
{
    FanyImeStatsBatchHeader header{};
    std::vector<FanyImeStatsEvent> events;
    FrameError error = DecodeFrame(data, size, header, events);
    if (error == FrameError::None)
    {
        // 原来比对的是 GetNamedPipeClientProcessId；进程内交帧时对端就是本进程。
        error = ValidateFrameSource(header, GetCurrentProcessId());
    }
    if (error != FrameError::None)
    {
        DIAG_LOGF(L"stats: dropped frame: {}", string_to_wstring(FrameErrorToString(error)));
        return false;
    }
    SubmitStatsEvents(std::move(events), header.dropped_count);
    return true;
}

void SubmitStatsEvents(std::vector<FanyImeStatsEvent> events, uint32_t dropped_count)
{
    StatsRunner().Post([events = std::move(events), dropped_count] {
        // A frame that fails processing is dropped here; the frame is the
        // only thing an exception could damage, so no state escapes.
        ProcessStatsEvents(events, dropped_count);
    });
}

void StatsPipeEventListenerLoopThread()
{
}

void ShutdownStatsPipe()
{
    StatsRunner().Stop();
    CloseSharedStatsStore();
}
} // namespace MsimeStats
