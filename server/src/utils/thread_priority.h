#pragma once

#include <pthread/qos.h>

// macOS：Win32 的线程优先级档位映射到 QoS 类（见 thread_priority.cpp）。数值与 Win32 一致，
// 调用方（ipc/event_listener_worker.cpp 的 THREAD_PRIORITY_ABOVE_NORMAL）不用改。
#ifndef THREAD_PRIORITY_NORMAL
#define THREAD_PRIORITY_IDLE (-15)
#define THREAD_PRIORITY_LOWEST (-2)
#define THREAD_PRIORITY_BELOW_NORMAL (-1)
#define THREAD_PRIORITY_NORMAL 0
#define THREAD_PRIORITY_ABOVE_NORMAL 1
#define THREAD_PRIORITY_HIGHEST 2
#define THREAD_PRIORITY_TIME_CRITICAL 15
#define THREAD_PRIORITY_ERROR_RETURN (0x7fffffff)
#endif

namespace ThreadPriority
{
// 档位 → QoS：ABOVE_NORMAL 及以上 = USER_INTERACTIVE，NORMAL = USER_INITIATED，
// BELOW_NORMAL = UTILITY，LOWEST / IDLE = BACKGROUND。
qos_class_t QosClassForPriority(int priority);
// 当前线程的档位（由 QoS 类反推；未指定 / DEFAULT 视为 NORMAL）。
int CurrentThreadPriority();
// 设当前线程的档位。系统拒绝时返回 false。
bool SetCurrentThreadPriority(int priority);

// RAII boost for the calling thread. The constructor is a no-op when disabled,
// when the current priority cannot be read, or when the new priority is
// rejected, so a rejected boost never interrupts the caller's work.
class ScopedBoost
{
  public:
    explicit ScopedBoost(int priority, bool enabled = true);
    ~ScopedBoost();

    ScopedBoost(const ScopedBoost &) = delete;
    ScopedBoost &operator=(const ScopedBoost &) = delete;

    bool active() const;

  private:
    // 恢复时用进入时原样的 QoS 类与相对优先级，不经档位换算，保证一字不差地还原。
    qos_class_t previous_class_ = QOS_CLASS_UNSPECIFIED;
    int previous_relative_ = 0;
    bool active_ = false;
};
} // namespace ThreadPriority
