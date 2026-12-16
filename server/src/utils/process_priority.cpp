#include "utils/process_priority.h"

#include <sys/resource.h>

#include <cerrno>

namespace ProcessPriority
{
PriorityRestoreResult RestoreInteractiveProcessPriority()
{
    PriorityRestoreResult result;

    // 参考实现：SetPriorityClass 只改 CPU 调度类，计划任务的默认优先级 7 还压低了内存优先级，
    // 要分开恢复。macOS 上对应的两项是 nice 值与 Darwin 后台状态，同样分开恢复、分开报告。
    //
    // nice 只能由非特权进程调大：已经是 0（或更高优先级的负值）就算成功，否则尝试调回 0，
    // 没有权限时如实报告 EPERM / EACCES。
    errno = 0;
    const int nice_value = getpriority(PRIO_PROCESS, 0);
    if (errno != 0)
        result.cpu_error = static_cast<DWORD>(errno);
    else if (nice_value <= 0 || setpriority(PRIO_PROCESS, 0, 0) == 0)
        result.cpu_ok = true;
    else
        result.cpu_error = static_cast<DWORD>(errno);

    // 离开 Darwin 后台状态（taskpolicy -b / setpriority(PRIO_DARWIN_BG) 设下的那一种）。
    if (setpriority(PRIO_DARWIN_PROCESS, 0, 0) == 0)
        result.memory_ok = true;
    else
        result.memory_error = static_cast<DWORD>(errno);

    return result;
}
} // namespace ProcessPriority
