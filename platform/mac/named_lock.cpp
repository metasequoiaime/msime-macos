#include "named_lock.h"

#include "app_paths.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace msime::mac
{
namespace
{
std::string SanitizeName(const std::string &name)
{
    std::string out;
    out.reserve(name.size());
    for (const char ch : name)
    {
        const bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
                        ch == '.' || ch == '_' || ch == '-';
        out.push_back(ok ? ch : '_');
    }
    return out;
}

// 进程内的一份状态：哪个线程持有、重入了几次、锁文件的 fd。
struct NamedState
{
    std::mutex mutex;
    std::condition_variable released;
    std::thread::id owner;
    int depth = 0;
    int fd = -1;
};

NamedState &StateFor(const std::string &name)
{
    static std::mutex registry_mutex;
    static std::map<std::string, std::unique_ptr<NamedState>> registry;
    std::lock_guard lock(registry_mutex);
    auto &slot = registry[name];
    if (!slot)
        slot = std::make_unique<NamedState>();
    return *slot;
}

int OpenLockFile(const std::string &name)
{
    const std::string path = NamedLockFilePath(name);
    return ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
}
} // namespace

std::string NamedLockFilePath(const std::string &name)
{
    return (TemporaryDirectory() / ("com.metasequoiaime." + SanitizeName(name) + ".lock")).string();
}

NamedMutexLock::NamedMutexLock(const std::string &name, int timeout_ms) : name_(name)
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = timeout_ms < 0 ? Clock::time_point::max() : Clock::now() + std::chrono::milliseconds(timeout_ms);
    NamedState &state = StateFor(name_);
    std::unique_lock lock(state.mutex);
    const auto self = std::this_thread::get_id();
    if (state.depth > 0 && state.owner == self)
    {
        ++state.depth;
        locked_ = true;
        return;
    }
    // 进程内先排队，拿到进程内的所有权后再去抢跨进程的文件锁。
    while (state.depth > 0)
    {
        if (timeout_ms < 0)
            state.released.wait(lock);
        else if (state.released.wait_until(lock, deadline) == std::cv_status::timeout && state.depth > 0)
            return;
    }
    if (state.fd < 0)
        state.fd = OpenLockFile(name_);
    if (state.fd < 0)
        return;
    for (;;)
    {
        if (::flock(state.fd, LOCK_EX | LOCK_NB) == 0)
            break;
        if (errno != EWOULDBLOCK && errno != EINTR)
            return;
        if (Clock::now() >= deadline)
            return;
        // 跨进程没有唤醒通知，短轮询。持锁的一方只做一次小文件读写，通常几毫秒就放。
        lock.unlock();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        lock.lock();
        if (state.depth > 0)
        {
            // 等待期间本进程别的线程拿走了：回到进程内排队。
            while (state.depth > 0)
            {
                if (timeout_ms < 0)
                    state.released.wait(lock);
                else if (state.released.wait_until(lock, deadline) == std::cv_status::timeout && state.depth > 0)
                    return;
            }
        }
    }
    state.owner = self;
    state.depth = 1;
    locked_ = true;
}

NamedMutexLock::~NamedMutexLock()
{
    if (!locked_)
        return;
    NamedState &state = StateFor(name_);
    std::lock_guard lock(state.mutex);
    if (--state.depth == 0)
    {
        state.owner = std::thread::id();
        if (state.fd >= 0)
            ::flock(state.fd, LOCK_UN);
        state.released.notify_one();
    }
}

SingleInstanceLock::SingleInstanceLock(const std::string &name)
{
    const int fd = OpenLockFile(name);
    if (fd < 0)
        return;
    if (::flock(fd, LOCK_EX | LOCK_NB) == 0)
    {
        fd_ = fd;
        return;
    }
    already_running_ = errno == EWOULDBLOCK;
    ::close(fd);
}

SingleInstanceLock::~SingleInstanceLock()
{
    if (fd_ >= 0)
    {
        ::flock(fd_, LOCK_UN);
        ::close(fd_);
    }
}
} // namespace msime::mac
