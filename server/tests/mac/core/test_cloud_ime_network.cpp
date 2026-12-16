// 真实联网的云输入冒烟测试：向 Google Input Tools 发一次固定的拼音 "nihao"（不含任何用户数据），
// 验证 WinHTTP → libcurl 的改写（utils/http_client.h）与代理接入点能拿到候选。
// 默认跳过（77）；设 MSIME_NETWORK_TESTS=1 才真的发请求。
#include "cloud/cloud_ime.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

int main()
{
    if (std::getenv("MSIME_NETWORK_TESTS") == nullptr)
    {
        std::printf("skip: set MSIME_NETWORK_TESTS=1 to run the real network request\n");
        return 77;
    }
    std::mutex mutex;
    std::condition_variable cv;
    std::string candidate;
    std::string pinyin;
    CloudIme::Start([&](const std::string &value, const std::string &input, uint64_t) {
        std::lock_guard lock(mutex);
        candidate = value;
        pinyin = input;
        cv.notify_all();
    });
    // 工作线程起来时先记下当前代号再等变化：输入要在它起来之后到（产品里按键总是晚于 Start）。
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CloudIme::OnInputChanged("nihao");
    std::unique_lock lock(mutex);
    const bool got = cv.wait_for(lock, std::chrono::seconds(15), [&] { return !candidate.empty(); });
    lock.unlock();
    CloudIme::Stop();
    std::printf("cloud candidate for %s: %s\n", pinyin.c_str(), candidate.c_str());
    return got && candidate == "你好" ? 0 : 1;
}
