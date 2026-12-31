// 按键到候选窗画完的延迟基准，不是测试，不进 ctest，手工运行：
//   METASEQUOIA_IME_DATA_DIR=<数据目录副本> METASEQUOIA_IME_CONFIG_DIR=<临时配置目录>
//   METASEQUOIA_IME_LOG_DIR=<临时目录> METASEQUOIA_IME_AUX_PORT_NAME=msime.bench bench_input_latency [轮数] [按键间隔毫秒]
// 会真的弹出候选窗。不选词，不写用户词库；仍请指向副本。
#define BOOL MSIME_WIN_BOOL
#include <windows.h>
#undef BOOL
#import <AppKit/AppKit.h>
#define BOOL MSIME_WIN_BOOL
#include "config/ime_config.h"
#include "core/text_service.h"
#include "defines/defines.h"
#include "defines/globals.h"
#include "global/globals.h"
#include "ime_service.h"
#include "ipc/ipc.h"
#include "window/window_bridge_mac.h"
#undef BOOL

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

double MillisecondsSince(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void Report(const char *name, std::vector<double> values)
{
    if (values.empty())
    {
        std::printf("%-26s no samples\n", name);
        return;
    }
    std::sort(values.begin(), values.end());
    const auto at = [&](double p) { return values[static_cast<size_t>(p * (values.size() - 1) + 0.5)]; };
    std::printf("%-26s n=%-5zu p50=%7.2f p90=%7.2f p99=%7.2f max=%7.2f ms\n", name, values.size(), at(0.5), at(0.9),
                at(0.99), at(1.0));
    std::fflush(stdout);
}

class NullClient final : public TextClient
{
  public:
    void SetMarkedText(const std::wstring &, size_t) override {}
    void InsertText(const std::wstring &) override {}
    void ClearMarkedText() override {}
    bool CaretAnchor(int point[2]) override
    {
        point[0] = 300;
        point[1] = 300;
        return true;
    }
    std::wstring TextBeforeCaret(size_t) override { return {}; }
    std::wstring TextAfterCaret(size_t) override { return {}; }
    bool ReplaceTextBeforeCaret(size_t, const std::wstring &) override { return false; }
    bool MoveCaret(int) override { return false; }
    bool MoveCaretNow(int) override { return false; }
    std::string BundleIdentifier() override { return "com.example.bench"; }
};

void Pump(double seconds)
{
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, true);
}

void Press(TextService &service, UINT vk, WCHAR ch)
{
    static std::uint64_t time = 1000;
    KeyInput key;
    key.kind = KeyInput::Kind::KeyDown;
    key.vk = vk;
    key.wch = ch;
    key.timeMs = ++time;
    service.HandleKey(key);
    key.kind = KeyInput::Kind::KeyUp;
    service.HandleKey(key);
}

// 双拼（小鹤）按键：常用词、短句和长句。
const std::vector<std::string> kInputs = {"nihc", "uurufa", "womfyiqiqu", "jbtmtmqibucoaeje", "vegewftiygglzfmejpjt"};

// worker 发布候选页的时刻。主线程要等消息循环返回才看得到，会把绘制也算进去，所以单独开线程盯着。
class PublishWatcher
{
  public:
    PublishWatcher() : thread_([this] { Run(); }) {}
    ~PublishWatcher()
    {
        stop_ = true;
        thread_.join();
    }
    void Arm(std::uint64_t generation, Clock::time_point start)
    {
        elapsed_ = -1;
        before_ = generation;
        start_ = start;
        armed_.store(true, std::memory_order_release);
    }
    double Take()
    {
        armed_ = false;
        return elapsed_;
    }

  private:
    void Run()
    {
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
        while (!stop_)
        {
            if (!armed_.load(std::memory_order_acquire))
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (Global::LoadCandidatePageSnapshot()->generation > before_)
            {
                elapsed_ = MillisecondsSince(start_);
                armed_ = false;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(20));
        }
    }
    std::atomic<bool> stop_{false}, armed_{false};
    std::atomic<std::uint64_t> before_{0};
    Clock::time_point start_;
    std::atomic<double> elapsed_{-1};
    std::thread thread_;
};

void BenchPipeline(int rounds, double gapMs)
{
    NullClient client;
    TextService service(&client);
    service.Activate();
    for (int i = 0; i < 400 && !service.IsFocusSessionReady(); ++i)
        Pump(0.01);
    PublishWatcher watcher;
    std::vector<double> handled, published, painted;
    size_t missed = 0;
    for (int round = -1; round < rounds; ++round)
    {
        for (const std::string &input : kInputs)
        {
            for (const char ch : input)
            {
                const auto before = Global::LoadCandidatePageSnapshot()->generation;
                // 观测线程平时在睡，先叫醒再计时。
                const auto start = Clock::now() + std::chrono::milliseconds(3);
                watcher.Arm(before, start);
                while (Clock::now() < start)
                {
                }
                Press(service, static_cast<UINT>(ch - 'a' + 'A'), static_cast<WCHAR>(ch));
                const double handledMs = MillisecondsSince(start);
                double paintedMs = -1;
                while (MillisecondsSince(start) < 300)
                {
                    if (Global::rendered_candidate_page_generation.load() > before)
                    {
                        paintedMs = MillisecondsSince(start);
                        break;
                    }
                    Pump(0.0005);
                }
                const double publishedMs = watcher.Take();
                if (round >= 0)
                {
                    handled.push_back(handledMs);
                    if (paintedMs < 0)
                        ++missed;
                    else
                    {
                        published.push_back(publishedMs);
                        painted.push_back(paintedMs);
                    }
                }
                // 异步补充的候选要先落定；间隔也决定处理器有没有降频，别设得比真实打字密太多。
                const auto settle = Clock::now();
                while (MillisecondsSince(settle) < gapMs)
                    Pump(0.002);
            }
            Press(service, VK_ESCAPE, 0x1B);
            const auto settle = Clock::now();
            while (MillisecondsSince(settle) < 30)
                Pump(0.002);
        }
    }
    Report("key: front end", handled);
    Report("key: page published", published);
    Report("key: painted", painted);
    if (missed)
        std::printf("keys without a frame: %zu\n", missed);
    service.Deactivate();
}

void BenchRender(const char *skin, int frames)
{
    if (!SetConfiguredCandidateSkin(skin))
    {
        std::printf("%-26s skipped\n", skin);
        return;
    }
    const std::vector<std::vector<const char *>> pages = {
        {"你好", "拟好", "你号", "泥壕", "倪浩", "你"},
        {"今天天气不错", "今天天气", "今天", "金田", "津田", "斤"},
        {"输入法", "输入", "书", "树", "数", "属"},
        {"这个问题应该怎么解决", "这个问题", "这个", "着", "者", "这"},
    };
    static std::uint64_t generation = 1ull << 40;
    std::vector<double> samples;
    for (int i = -5; i < frames; ++i)
    {
        @autoreleasepool
        {
            auto page = std::make_shared<Global::CandidatePageSnapshot>();
            for (const char *word : pages[static_cast<size_t>(i + 8) % pages.size()])
            {
                CandidateViewItem view;
                view.text = word;
                page->page_views.push_back(view);
            }
            page->page_count = 2;
            page->page_item_count = static_cast<int>(page->page_views.size());
            page->has_next_page = true;
            page->generation = ++generation;
            Global::PublishCandidatePageSnapshot(page);
            Global::Point[0] = 300;
            Global::Point[1] = 300;
            const auto start = Clock::now();
            SendMessageW(::global_hwnd, WM_SHOW_MAIN_WINDOW, 0, 0);
            if (i >= 0)
                samples.push_back(MillisecondsSince(start));
            if (Global::rendered_candidate_page_generation.load() != generation)
                std::printf("frame not painted\n");
            Pump(0.001);
        }
    }
    Report((std::string("render ") + skin).c_str(), samples);
}
} // namespace

int main(int argc, char **argv)
{
    if (!std::getenv("METASEQUOIA_IME_CONFIG_DIR") || !std::getenv("METASEQUOIA_IME_DATA_DIR"))
        return 2;
    const int rounds = argc > 1 ? (std::max)(1, std::atoi(argv[1])) : 5;
    @autoreleasepool
    {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp finishLaunching];
        ImeServiceOptions options;
        options.background_services = false;
        options.aux_listener = false;
        if (!StartImeService(options))
            return 1;
        BenchPipeline(rounds, argc > 2 ? std::atof(argv[2]) : 60);
        const std::string original = GetConfiguredCandidateSkin();
        for (const char *skin : {"fluent", "anime-demo", "bigfish", "sogou", "acrylic", "liquid-glass", "wechat_glass"})
            BenchRender(skin, 20 * rounds);
        SetConfiguredCandidateSkin(original);
        StopImeService();
    }
    return 0;
}
