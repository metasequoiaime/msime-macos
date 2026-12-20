// macOS：参考实现 server/src/main.cpp（WinMain）的对应物，改成进程内启动/停止（ime_service.h）。
// 启动顺序与参考实现一致：日志 → 配置 → 待生效的模型更新 → 语音 → 输入会话 → 任务线程与传输 →
// 窗口 → 云/AI/英文/翻译/混输等后台服务 → 拆字表与繁体字典预热 → 更新轮询。
// 参考实现里 WinMain 自己跑消息循环；这里的消息循环属于 NSApplication（macos/src/imk/main.mm），
// StartImeService 只做初始化并返回。单实例与 Watchdog 不需要：IMK 进程由系统按需拉起，每个用户会话一个。
#include "ime_service.h"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "ipc/event_listener.h"
#include "ipc/event_listener_internal.h"
#include "ipc/inproc_transport.h"
#include "log/fanylog.h"
#include "window/window_bridge_mac.h"
#include "ipc/ipc.h"
#include "config/ime_config.h"
#include "conversion/chinese_converter.h"
#include "clipboard/clipboard_history.h"
#include <fmt/xchar.h>
#include <spdlog/spdlog.h>
#include "cloud/cloud_ime.h"
#include "cloud/cloud_translation.h"
#include "ai/ai_assistant.h"
#include "english/english_ime.h"
#include "mixed/mixed_candidates.h"
#include "engine/neural/rescore_worker.h"
#include "engine/contracts/assets/assets.h"
#include "engine/core/runtime_paths.h"
#include "engine/local_modes/radical_query.h"
#include "global/globals.h"
#include "defines/globals.h"
#include "utils/common_utils.h"
#include "utils/dr_dict_dock.h"
#include "utils/hanzi_pinyin.h"
#include "session/session_factory.h"
#include "settings/collocation_model.h"
#include "settings/update_check.h"
#include "statistics/stats_pipe.h"
#include "voice-input/voice_input_service.h"
#include "platform/mac/aux_channel.h"
#include "platform/mac/main_thread.h"

namespace
{
const char *SchemeTypeToString(SchemeType scheme_type)
{
    switch (scheme_type)
    {
    case SchemeType::Quanpin:
        return "quanpin";
    case SchemeType::Shuangpin:
        return "shuangpin";
    case SchemeType::Wubi:
        return "wubi";
    case SchemeType::JapaneseRomaji:
        return "japanese-romaji";
    default:
        return "unknown";
    }
}

std::mutex g_service_mutex;
bool g_service_running = false;
ImeServiceOptions g_options;
std::thread g_pipe_worker;
std::thread g_radical_warmup;
bool g_windows_created = false;

std::string DataFile(const char *name)
{
    return (std::filesystem::path(CommonUtils::get_ime_data_path()) / name).string();
}

void StartBackgroundServices()
{
    CloudIme::Start([](const std::string &candidate, const std::string &pinyin, uint64_t generation) {
        FanyNamedPipe::EnqueueCloudCandidate(candidate, pinyin, generation);
    });
    AiAssistant::Start([](const std::string &candidate, const std::string &identity, uint64_t generation) {
        FanyNamedPipe::EnqueueAiCandidate(candidate, identity, generation);
    });
    // 神经整句重排：打分在引擎自己的后台线程上跑，算完通过这个回调回到任务队列，由队列去重查候选。
    neural::RescoreWorker::instance().set_ready_callback([] { FanyNamedPipe::EnqueueRescoredCandidates(); });
}
} // namespace

bool StartImeService(const ImeServiceOptions &options)
{
    std::lock_guard lock(g_service_mutex);
    if (g_service_running)
    {
        return true;
    }
    g_options = options;

    InitializeSpdLog();

    // Initialize config
    InitImeConfig();
    // 上一次退出时未能落位的模型更新在这里生效：必须早于任何会话创建（此时还没有 .gram 映射）。
    collocation::ApplyPendingUpdates();
    if (!options.headless)
    {
        VoiceInput::Initialize();
    }
    Global::candidate_ui.page_size = GetConfiguredCandidatePageSize();

    ::InitIpc();
    g_inputSession = CreateInputSessionFromConfig();
    const std::string configured_backend = DescribeConfiguredInputSessionBackendFromConfig();
    const std::string effective_backend = DescribeEffectiveInputSessionBackendFromConfig();
    spdlog::info("Input session backend configured={}, effective={}, scheme={}",
                 configured_backend.empty() ? "legacy" : configured_backend, effective_backend,
                 SchemeTypeToString(g_inputSession->current_scheme_type()));

    // 任务线程（参考实现的 pipe_worker）与进程内传输（取代 Main/ToTsf/ToTsfWorker 三条管道的监听线程）。
    pipe_running = true;
    g_pipe_worker = std::thread(FanyNamedPipe::WorkerThread);
    // 统计管道 → 进程内：前端交来的帧照原线格式交给 server-core 的统计线程。
    FanyImeInproc::SetStatsFrameSink(
        [](const std::vector<uint8_t> &frame) { (void)MsimeStats::SubmitStatsFrame(frame.data(), frame.size()); });
    if (!FanyNamedPipe::StartInprocTransport())
    {
        spdlog::error("in-process transport failed to start");
    }

    if (!options.headless)
    {
        // 窗口只能在主线程上建：StartImeService 在主线程调用时直接建，否则投递过去。
        msime::mac::RunOnMainThread([] {
            g_windows_created = CreateImeWindows();
            FanyNamedPipe::ReplayDeferredClientActivation();
            FanyNamedPipe::RegisterStatusSnapshotWindow(::global_hwnd_ftb);
        });
    }

    if (options.aux_listener)
    {
        // 参考实现的 Aux 管道（设置进程 → Server 的文本通知）。回调在主线程上执行。
        if (!msime::mac::StartAuxListener([](const std::wstring &message) { FanyNamedPipe::HandleAuxMessage(message); }))
        {
            spdlog::warn("aux channel {} is owned by another process", msime::mac::AuxPortName());
        }
    }

    if (options.background_services)
    {
        StartBackgroundServices();
    }
    EnglishIme::Start(
        DataFile("english.db"),
        [](std::vector<WordItem> candidates, const std::string &input, uint64_t generation) {
            FanyNamedPipe::EnqueueEnglishCandidates(std::move(candidates), input, generation);
        },
        [](std::vector<EnglishIme::TranslationResult> results, uint64_t generation) {
            FanyNamedPipe::EnqueueCandidateTranslations(std::move(results), generation);
        });
    // 候选旁的音标（english.db 的 en_ipa）。
    EnglishIme::SetPhoneticsCallback([](std::vector<EnglishIme::Phonetic> phonetics) {
        FanyNamedPipe::EnqueueCandidatePhonetics(std::move(phonetics));
    });
    if (options.background_services)
    {
        CloudTranslation::Start(DataFile("english.db"),
                                [](std::vector<EnglishIme::TranslationResult> results, uint64_t generation) {
                                    FanyNamedPipe::EnqueueCandidateTranslations(std::move(results), generation, true);
                                });
    }
    MixedCandidates::Start(DataFile("english.db"), DataFile("others.db"),
                           [](MixedCandidates::Result result, const std::string &input, uint64_t generation) {
                               FanyNamedPipe::EnqueueMixedCandidates(std::move(result), input, generation);
                           });
    // 英文候选模式里停靠在候选窗旁的 DR Dict 弹窗（词典里的音标与释义）。
    DrDictDock::Start();
    // U 模式第一次查询要解析十几万行的拆字表、加载 cpp-pinyin 词典，放在按键回复里会卡住 Shift+U
    // 之后的第一个字母。没开这个模式的用户不多读这两份数据。
    if (GetConfiguredRadicalModeEnabled())
    {
        g_radical_warmup = std::thread([] {
            metasequoia::local_modes::preload_radical_table(
                metasequoia::RuntimePaths::legacy().resource(metasequoia::assets::radical_decomposition));
            (void)HanziPinyin::Engine();
        });
    }

    // 繁体模式的候选要按 s2t、t2tw、t2hk 与单字字表展开写法，几份字典第一次载入同样不该落在按键上。
    if (GetConfiguredCharacterSet() == "traditional")
        ChineseConverter::PreloadInBackground();

    if (options.background_services)
    {
        // 自动下载安装包的后台轮询。只在开着输入法进程时跑。
        update_check::StartPolling();
        ClipboardMonitor::Sync(ClipboardHistory::IsEnabled());
    }

    g_service_running = true;
    spdlog::info("MetasequoiaIME service started (headless={}, background={})", options.headless,
                 options.background_services);
    return true;
}

void StopImeService()
{
    std::lock_guard lock(g_service_mutex);
    if (!g_service_running)
    {
        return;
    }
    g_service_running = false;

    if (g_options.aux_listener)
    {
        msime::mac::StopAuxListener();
    }
    update_check::StopPolling();
    FanyNamedPipe::RegisterStatusSnapshotWindow(nullptr);

    EnglishIme::Stop();
    CloudTranslation::Stop();
    MixedCandidates::Stop();
    if (g_options.background_services)
    {
        AiAssistant::Stop();
        CloudIme::Stop();
        ClipboardMonitor::Stop();
    }
    DrDictDock::Stop();
    if (!g_options.headless)
    {
        VoiceInput::Shutdown();
    }
    if (g_radical_warmup.joinable())
        g_radical_warmup.join();
    ChineseConverter::JoinBackgroundPreload();

    // 先停传输（不再有新帧入队），再停任务线程。
    FanyNamedPipe::StopInprocTransport();
    FanyImeInproc::SetStatsFrameSink({});
    MsimeStats::ShutdownStatsPipe();
    pipe_running = false;
    pipe_queueCv.notify_one();
    if (g_pipe_worker.joinable())
        g_pipe_worker.join();
    FanyNamedPipe::ShutdownDictionaryWriter();
    // Release both session owners before the decoder service and its mutex
    // are destroyed by C++ static teardown.
    event_listener_detail::g_r_mode_original_session.reset();
    g_inputSession.reset();

    if (g_windows_created)
    {
        msime::mac::RunOnMainThread([] { DestroyImeWindows(); });
        g_windows_created = false;
    }
    ::CloseIpc();
    spdlog::info("MetasequoiaIME service stopped");
    spdlog::default_logger()->flush();
}

bool IsImeServiceRunning()
{
    std::lock_guard lock(g_service_mutex);
    return g_service_running;
}

void RequestImeServiceExit(int exit_code)
{
    StopImeService();
    std::_Exit(exit_code);
}
