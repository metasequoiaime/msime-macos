#pragma once

#include <string>

// 跨进程的具名互斥量，对应参考实现里 CreateMutexW(L"Local\\...") + WaitForSingleObject。
//
// 语义与 Win32 具名互斥量对齐：
// - 同一进程内同一线程可以重入（递归计数），不同线程互斥；
// - 不同进程之间通过 $TMPDIR 下的锁文件 + flock(LOCK_EX) 互斥。$TMPDIR 是每用户的，等价于
//   Win32 的 Local\ 命名空间（会话内可见）；
// - 持有者进程崩溃时内核自动释放 flock，相当于 WAIT_ABANDONED 后照常拿到锁。
namespace msime::mac
{
class NamedMutexLock
{
  public:
    // name 只取 [A-Za-z0-9._-]，其余字符换成 '_'，例如 "MetasequoiaIme.ConfigFile"。
    // timeout_ms < 0 表示无限等待。
    NamedMutexLock(const std::string &name, int timeout_ms);
    ~NamedMutexLock();
    NamedMutexLock(const NamedMutexLock &) = delete;
    NamedMutexLock &operator=(const NamedMutexLock &) = delete;

    bool locked() const
    {
        return locked_;
    }
    explicit operator bool() const
    {
        return locked_;
    }

  private:
    std::string name_;
    bool locked_ = false;
};

// 单实例守卫：对应 CreateMutexW + GetLastError() == ERROR_ALREADY_EXISTS。持有期间别的进程
// 用同一个名字再建就是 already_running。进程退出时自动释放。
class SingleInstanceLock
{
  public:
    explicit SingleInstanceLock(const std::string &name);
    ~SingleInstanceLock();
    SingleInstanceLock(const SingleInstanceLock &) = delete;
    SingleInstanceLock &operator=(const SingleInstanceLock &) = delete;

    bool is_valid() const
    {
        return fd_ >= 0 || already_running_;
    }
    bool already_running() const
    {
        return already_running_;
    }

  private:
    int fd_ = -1;
    bool already_running_ = false;
};

// 锁文件路径：$TMPDIR/com.metasequoiaime.<name>.lock。
std::string NamedLockFilePath(const std::string &name);
} // namespace msime::mac
