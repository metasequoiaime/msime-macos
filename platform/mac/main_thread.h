#pragma once

#include <functional>

namespace msime::mac
{
// 投递到 AppKit 主线程异步执行，对应参考实现里 PostMessage 到 UI 线程。任何线程都可调用；
// 同一线程投递的任务按投递顺序执行。
void PostToMainThread(std::function<void()> task);
// 在主线程上就直接执行，否则同 PostToMainThread。
void RunOnMainThread(std::function<void()> task);
// 延迟 delay_ms 毫秒后在主线程执行（对应 SetTimer 的一次性用法）。
void PostToMainThreadAfter(double delay_ms, std::function<void()> task);
bool IsMainThread();
} // namespace msime::mac
