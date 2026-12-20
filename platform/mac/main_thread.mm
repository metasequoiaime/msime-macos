#include "main_thread.h"

#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <pthread.h>

namespace msime::mac
{
namespace
{
void Invoke(void *context)
{
    auto *task = static_cast<std::function<void()> *>(context);
    try
    {
        (*task)();
    }
    catch (...)
    {
        // A queued main-thread task is a C callback boundary; never let an exception cross dispatch_async_f.
    }
    delete task;
}
} // namespace

void PostToMainThread(std::function<void()> task)
{
    dispatch_async_f(dispatch_get_main_queue(), new std::function<void()>(std::move(task)), Invoke);
}

void RunOnMainThread(std::function<void()> task)
{
    if (IsMainThread())
    {
        task();
        return;
    }
    PostToMainThread(std::move(task));
}

void PostToMainThreadAfter(double delay_ms, std::function<void()> task)
{
    const auto when = dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(delay_ms * NSEC_PER_MSEC));
    dispatch_after_f(when, dispatch_get_main_queue(), new std::function<void()>(std::move(task)), Invoke);
}

bool IsMainThread()
{
    return pthread_main_np() != 0;
}
} // namespace msime::mac
