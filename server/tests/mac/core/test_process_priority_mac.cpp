// macOS 版 server/tests/src/test_process_priority.cpp。参考实现把进程压到 BELOW_NORMAL + 低内存
// 优先级，再验证 RestoreInteractiveProcessPriority 把两样都恢复。macOS 上对应的「被压低」状态是
// Darwin 后台状态（PRIO_DARWIN_BG，taskpolicy -b 设的那种：CPU、I/O、内存一起降级），nice 值
// 非特权进程调大了就回不来，所以只验证它保持在 0 时报告成功。
#include "utils/process_priority.h"

#include <sys/resource.h>

#include <cerrno>
#include <cstdio>

namespace
{
constexpr int kSkipExitCode = 77;

bool IsDarwinBackground(int &value)
{
    errno = 0;
    value = getpriority(PRIO_DARWIN_PROCESS, 0);
    return errno == 0;
}
} // namespace

int main()
{
    errno = 0;
    const int nice_value = getpriority(PRIO_PROCESS, 0);
    if (errno != 0 || nice_value > 0)
    {
        std::printf("skip: process already runs at nice %d\n", nice_value);
        return kSkipExitCode;
    }
    if (setpriority(PRIO_DARWIN_PROCESS, 0, PRIO_DARWIN_BG) != 0)
    {
        std::printf("skip: cannot enter the Darwin background state (errno=%d)\n", errno);
        return kSkipExitCode;
    }
    int lowered = 0;
    if (!IsDarwinBackground(lowered) || lowered == 0)
    {
        std::printf("skip: background state did not stick (value=%d)\n", lowered);
        (void)setpriority(PRIO_DARWIN_PROCESS, 0, 0);
        return kSkipExitCode;
    }

    const ProcessPriority::PriorityRestoreResult result = ProcessPriority::RestoreInteractiveProcessPriority();
    int restored = -1;
    const bool read = IsDarwinBackground(restored);
    const bool ok = result.cpu_ok && result.memory_ok && read && restored == 0 && getpriority(PRIO_PROCESS, 0) == 0;
    std::printf("restore cpu_ok=%d cpu_error=%u memory_ok=%d memory_error=%u background=%d\n", result.cpu_ok ? 1 : 0,
                result.cpu_error, result.memory_ok ? 1 : 0, result.memory_error, restored);
    (void)setpriority(PRIO_DARWIN_PROCESS, 0, 0);
    return ok ? 0 : 1;
}
