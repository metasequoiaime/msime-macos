// macOS 版 server/tests/src/test_thread_priority.cpp：Win32 线程优先级档位映射到 QoS 类
// （utils/thread_priority.h）。同样驱动真实的系统调用：守卫必须把线程抬到 ABOVE_NORMAL（QoS
// USER_INTERACTIVE），并且原样恢复进入时的档位；系统拒绝时跳过（77）。
#include "utils/thread_priority.h"

#include <pthread.h>

#include <cstdio>
#include <thread>

namespace
{
constexpr int kSkipExitCode = 77;

bool SetOrSkip(int priority, const char *name)
{
    if (!ThreadPriority::SetCurrentThreadPriority(priority))
    {
        std::printf("skip: cannot set current thread priority to %s\n", name);
        return false;
    }
    const int actual = ThreadPriority::CurrentThreadPriority();
    if (actual != priority)
    {
        std::printf("skip: thread priority did not become %s (got %d)\n", name, actual);
        return false;
    }
    return true;
}

int Run()
{
    if (!SetOrSkip(THREAD_PRIORITY_NORMAL, "normal"))
        return kSkipExitCode;
    if (!SetOrSkip(THREAD_PRIORITY_ABOVE_NORMAL, "above normal"))
        return kSkipExitCode;
    if (!SetOrSkip(THREAD_PRIORITY_NORMAL, "normal"))
        return kSkipExitCode;

    bool ok = true;
    {
        ThreadPriority::ScopedBoost disabled(THREAD_PRIORITY_ABOVE_NORMAL, false);
        const int priority = ThreadPriority::CurrentThreadPriority();
        if (disabled.active() || priority != THREAD_PRIORITY_NORMAL)
        {
            std::printf("disabled guard active=%d priority=%d\n", disabled.active() ? 1 : 0, priority);
            ok = false;
        }
    }
    {
        ThreadPriority::ScopedBoost boost(THREAD_PRIORITY_ABOVE_NORMAL);
        const int boosted = ThreadPriority::CurrentThreadPriority();
        ok = ok && boost.active() && boosted == THREAD_PRIORITY_ABOVE_NORMAL &&
             qos_class_self() == QOS_CLASS_USER_INTERACTIVE;
        std::printf("boost active=%d priority=%d\n", boost.active() ? 1 : 0, boosted);
    }
    if (ThreadPriority::CurrentThreadPriority() != THREAD_PRIORITY_NORMAL)
    {
        std::printf("expected normal after guard destruction\n");
        ok = false;
    }

    // 从 BELOW_NORMAL（UTILITY）进入，证明恢复的是进入时的值而不是写死的 NORMAL。
    if (!ok)
        return 1;
    if (!SetOrSkip(THREAD_PRIORITY_BELOW_NORMAL, "below normal"))
        return kSkipExitCode;
    {
        ThreadPriority::ScopedBoost boost(THREAD_PRIORITY_ABOVE_NORMAL);
        ok = boost.active() && ThreadPriority::CurrentThreadPriority() == THREAD_PRIORITY_ABOVE_NORMAL;
    }
    if (ThreadPriority::CurrentThreadPriority() != THREAD_PRIORITY_BELOW_NORMAL ||
        qos_class_self() != QOS_CLASS_UTILITY)
    {
        std::printf("expected below normal (utility) after guard destruction\n");
        ok = false;
    }
    return ok ? 0 : 1;
}
} // namespace

int main()
{
    // 在一个普通 pthread 上跑：主线程的 QoS 由系统管理（启动时是 USER_INTERACTIVE）。
    int result = 1;
    std::thread worker([&result] { result = Run(); });
    worker.join();
    return result;
}
