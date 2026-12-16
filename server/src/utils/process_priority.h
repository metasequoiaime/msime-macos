#pragma once

#include <windows.h>

namespace ProcessPriority
{
// macOS：cpu_* 对应进程的 nice 值（PRIO_PROCESS），memory_* 对应 Darwin 的后台状态
// （PRIO_DARWIN_PROCESS / PRIO_DARWIN_BG：被放进后台时 CPU、I/O 与内存都降级，相当于 Windows 上
// 被计划任务一起压低的 CPU 类与内存优先级）。错误码是 errno。
struct PriorityRestoreResult
{
    bool cpu_ok = false;
    DWORD cpu_error = 0;
    bool memory_ok = false;
    DWORD memory_error = 0;
};

// Restores the process-wide CPU and memory priorities to the interactive
// defaults. Kept independent per component so a partial failure can be logged
// without stopping the caller.
PriorityRestoreResult RestoreInteractiveProcessPriority();
} // namespace ProcessPriority
