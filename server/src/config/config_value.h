#pragma once

// LoadImeConfig 会在任意一个调用 ReloadImeConfigIfChanged 的线程上改写配置全局量（主线程定时器、统计线程、
// worker、语音浮层），其他线程同时在读。std::string 与结构体不能裸读裸写，这里给每个值配一把自己的锁：
// 读拿到的是副本，写整体替换。锁只包住一次拷贝或移动，不跨文件读写，也不会嵌套，所以没有锁顺序问题。

#include <mutex>
#include <utility>

namespace ime_config_detail
{
template <typename T> class ConfigValue
{
  public:
    ConfigValue() = default;
    explicit ConfigValue(T value) : value_(std::move(value))
    {
    }
    ConfigValue(const ConfigValue &) = delete;
    ConfigValue &operator=(const ConfigValue &) = delete;

    ConfigValue &operator=(T value)
    {
        std::lock_guard lock(mutex_);
        // 换出旧值，让它在锁外析构。
        std::swap(value_, value);
        return *this;
    }

    T load() const
    {
        std::lock_guard lock(mutex_);
        return value_;
    }
    operator T() const
    {
        return load();
    }

    // 改结构体里的个别成员用。change 在锁内运行，不得做文件读写，也不得再访问同一个值。
    template <typename Change> void update(Change &&change)
    {
        std::lock_guard lock(mutex_);
        change(value_);
    }

    template <typename U> bool operator==(const U &other) const
    {
        std::lock_guard lock(mutex_);
        return value_ == other;
    }

  private:
    mutable std::mutex mutex_;
    T value_{};
};
} // namespace ime_config_detail
