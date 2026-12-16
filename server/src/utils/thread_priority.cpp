#include "utils/thread_priority.h"

#include <pthread.h>

namespace ThreadPriority
{
qos_class_t QosClassForPriority(int priority)
{
    if (priority >= THREAD_PRIORITY_ABOVE_NORMAL)
        return QOS_CLASS_USER_INTERACTIVE;
    if (priority == THREAD_PRIORITY_NORMAL)
        return QOS_CLASS_USER_INITIATED;
    if (priority == THREAD_PRIORITY_BELOW_NORMAL)
        return QOS_CLASS_UTILITY;
    return QOS_CLASS_BACKGROUND;
}

int CurrentThreadPriority()
{
    switch (qos_class_self())
    {
    case QOS_CLASS_USER_INTERACTIVE:
        return THREAD_PRIORITY_ABOVE_NORMAL;
    case QOS_CLASS_UTILITY:
        return THREAD_PRIORITY_BELOW_NORMAL;
    case QOS_CLASS_BACKGROUND:
        return THREAD_PRIORITY_LOWEST;
    case QOS_CLASS_USER_INITIATED:
    case QOS_CLASS_DEFAULT:
    case QOS_CLASS_UNSPECIFIED:
    default:
        return THREAD_PRIORITY_NORMAL;
    }
}

bool SetCurrentThreadPriority(int priority)
{
    return pthread_set_qos_class_self_np(QosClassForPriority(priority), 0) == 0;
}

ScopedBoost::ScopedBoost(int priority, bool enabled)
{
    if (!enabled)
        return;

    qos_class_t previous = QOS_CLASS_UNSPECIFIED;
    int relative = 0;
    if (pthread_get_qos_class_np(pthread_self(), &previous, &relative) != 0)
        return;

    if (pthread_set_qos_class_self_np(QosClassForPriority(priority), 0) == 0)
    {
        previous_class_ = previous;
        previous_relative_ = relative;
        active_ = true;
    }
}

ScopedBoost::~ScopedBoost()
{
    if (active_)
    {
        // Restoration is best-effort: the task already ran at the boosted
        // priority, and a failure here must not mask that work. An unspecified
        // entry class cannot be set back explicitly; DEFAULT is what the
        // scheduler used for it.
        const qos_class_t restore = previous_class_ == QOS_CLASS_UNSPECIFIED ? QOS_CLASS_DEFAULT : previous_class_;
        (void)pthread_set_qos_class_self_np(restore, previous_relative_);
    }
}

bool ScopedBoost::active() const
{
    return active_;
}
} // namespace ThreadPriority
