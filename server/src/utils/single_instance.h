#pragma once

#include <windows.h>

#include "platform/mac/named_lock.h"
#include "platform/mac/string_convert.h"

#include <memory>
#include <string>

namespace CommonUtils
{
// macOS：参考实现用具名互斥量（CreateMutexW + ERROR_ALREADY_EXISTS）。这里换成 $TMPDIR 下锁文件
// 上的 flock（platform/mac/named_lock.h）：持有者进程退出时由内核释放，和互斥量随进程销毁一致。
// 名字里的 "Local\\" 前缀与非法字符在 NamedLockFilePath 里统一换掉。
class SingleInstanceGuard
{
  public:
    explicit SingleInstanceGuard(const wchar_t *mutex_name) noexcept
        : lock_(std::make_unique<msime::mac::SingleInstanceLock>(msime::text::WideToUtf8(mutex_name ? mutex_name : L"")))
    {
    }

    SingleInstanceGuard(const SingleInstanceGuard &) = delete;
    SingleInstanceGuard &operator=(const SingleInstanceGuard &) = delete;

    [[nodiscard]] bool is_valid() const noexcept
    {
        return lock_ && lock_->is_valid();
    }
    [[nodiscard]] bool already_running() const noexcept
    {
        return lock_ && lock_->already_running();
    }

  private:
    std::unique_ptr<msime::mac::SingleInstanceLock> lock_;
};
} // namespace CommonUtils
