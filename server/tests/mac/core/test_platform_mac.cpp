// server-core 在 macOS 上新增 / 重写的平台层的测试：Aux 通道（进程内与跨进程）、配置通知的投递、
// 钥匙串凭证加密、具名锁（含跨进程）、加密原语、系统代理解析、剪贴板历史存储、cpp-pinyin 词典、
// CoreText 字体、屏幕贴边。没有参考实现的对应用例，数据与断言是新写的。
//
// 跨进程的用例把本程序自己再起一份当对端：子进程由环境变量 MSIME_TEST_CHILD 选择角色，在 main
// 之前（静态初始化里）做完就 _exit，不会跑到测试注册表。
#include "tests/includes/test_framework.h"

#include "clipboard/clipboard_history.h"
#include "config/credential_protection.h"
#include "config/ime_config.h"
#include "defines/defines.h"
#include "platform/mac/app_paths.h"
#include "platform/mac/aux_channel.h"
#include "platform/mac/crypto.h"
#include "platform/mac/fonts.h"
#include "platform/mac/named_lock.h"
#include "platform/mac/string_convert.h"
#include "platform/mac/system_settings.h"
#include "statistics/stats_aggregate.h"
#include "statistics/stats_frames.h"
#include "utils/hanzi_pinyin.h"
#include "utils/network_proxy.h"
#include "utils/window_utils.h"

#include <CoreFoundation/CoreFoundation.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

extern char **environ;

namespace
{
using namespace std::chrono_literals;

// ---- 子进程角色 --------------------------------------------------------------------------------
const bool kChildRole = [] {
    const char *role = std::getenv("MSIME_TEST_CHILD");
    if (role == nullptr)
        return false;
    const std::string which = role;
    if (which == "send-aux")
    {
        const char *message = std::getenv("MSIME_TEST_CHILD_ARG");
        const bool sent = msime::mac::SendAuxMessage(msime::text::Utf8ToWide(message ? message : ""), 2.0);
        _exit(sent ? 0 : 3);
    }
    if (which == "hold-lock")
    {
        msime::mac::NamedMutexLock lock("MetasequoiaIme.ctest.CrossProcessLock", 1000);
        if (!lock)
            _exit(4);
        // 告诉父进程已经拿到锁，然后抓住 800ms。
        const char *ready = std::getenv("MSIME_TEST_CHILD_ARG");
        if (ready)
            std::filesystem::create_directories(ready);
        std::this_thread::sleep_for(800ms);
        _exit(0);
    }
    _exit(5);
}();

pid_t SpawnChild(const char *role, const std::string &arg)
{
    std::vector<std::string> env_storage;
    for (char **entry = environ; *entry; ++entry)
        env_storage.emplace_back(*entry);
    env_storage.push_back(std::string("MSIME_TEST_CHILD=") + role);
    env_storage.push_back("MSIME_TEST_CHILD_ARG=" + arg);
    std::vector<char *> envp;
    for (auto &item : env_storage)
        envp.push_back(item.data());
    envp.push_back(nullptr);
    std::string exe = msime::mac::ExecutablePath().string();
    char *argv[] = {exe.data(), nullptr};
    pid_t pid = 0;
    REQUIRE(posix_spawn(&pid, exe.c_str(), nullptr, nullptr, argv, envp.data()) == 0);
    return pid;
}

int WaitChild(pid_t pid)
{
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

// 跑主线程的事件循环，直到 done 为真或超时。Aux 回调与 PostToMainThread 都投到主队列上。
bool PumpMainUntil(const std::function<bool()> &done, std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!done())
    {
        if (std::chrono::steady_clock::now() >= deadline)
            return false;
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, true);
    }
    return true;
}

std::filesystem::path TestTemp(const std::string &leaf)
{
    const char *root = std::getenv("METASEQUOIA_IME_TEST_TEMP");
    std::filesystem::path base = root ? std::filesystem::path(root) : std::filesystem::temp_directory_path();
    return base / (leaf + "-" + std::to_string(getpid()));
}
} // namespace

// ---- Aux 通道 ---------------------------------------------------------------------------------
TEST_CASE(aux_channel_delivers_in_process_on_main_thread)
{
    std::vector<std::wstring> received;
    bool on_main = true;
    REQUIRE(msime::mac::StartAuxListener([&](const std::wstring &message) {
        on_main = on_main && pthread_main_np() != 0;
        received.push_back(message);
    }));
    REQUIRE(msime::mac::IsAuxListenerRunning());
    REQUIRE(msime::mac::SendAuxMessage(L"ConfigChanged"));
    REQUIRE(msime::mac::SendAuxMessage(L"InstallUpdate|MetasequoiaIME_macOS_v1.2.3.pkg"));
    REQUIRE(PumpMainUntil([&] { return received.size() >= 2; }, 2000ms));
    REQUIRE(on_main);
    REQUIRE(received[0] == L"ConfigChanged");
    REQUIRE(received[1] == L"InstallUpdate|MetasequoiaIME_macOS_v1.2.3.pkg");
    msime::mac::StopAuxListener();
    REQUIRE(!msime::mac::IsAuxListenerRunning());
}

TEST_CASE(aux_channel_delivers_across_processes_through_the_message_port)
{
    std::vector<std::wstring> received;
    REQUIRE(msime::mac::StartAuxListener([&](const std::wstring &message) { received.push_back(message); }));
    // 非 ASCII 的消息原样到达（UTF-8 编码在端口上）。
    const pid_t child = SpawnChild("send-aux", "StopServerForBackup|测试");
    // 子进程的发送在端口那头的私有队列里收下，回调再转投主线程：父进程一边等一边跑主循环。
    bool delivered = PumpMainUntil([&] { return !received.empty(); }, 5000ms);
    REQUIRE_EQ(WaitChild(child), 0);
    REQUIRE(delivered);
    REQUIRE(received[0] == L"StopServerForBackup|测试");

    // 强制走端口（本进程既是发送方又是监听方）同样能到达。
    REQUIRE(msime::mac::SendAuxMessageViaPort(L"RestartServer"));
    REQUIRE(PumpMainUntil([&] { return received.size() >= 2; }, 2000ms));
    REQUIRE(received[1] == L"RestartServer");
    msime::mac::StopAuxListener();
}

TEST_CASE(aux_channel_send_fails_fast_without_a_listener)
{
    msime::mac::StopAuxListener();
    const auto started = std::chrono::steady_clock::now();
    REQUIRE(!msime::mac::SendAuxMessage(L"ConfigChanged"));
    REQUIRE(std::chrono::steady_clock::now() - started < 1s);
    // 子进程那头同理：没有监听方时立即失败（退出码 3）。
    REQUIRE_EQ(WaitChild(SpawnChild("send-aux", "ConfigChanged")), 3);
}

TEST_CASE(config_notifications_use_the_in_process_sink_then_the_aux_channel)
{
    // 输入法进程里：window 模块注册了接收函数，通知按原来的窗口消息投到主线程。
    std::vector<std::pair<UINT, WPARAM>> messages;
    SetImeServerWindowMessageSink([&](UINT message, WPARAM wParam) { messages.emplace_back(message, wParam); });
    NotifyImeServerCandidateSkinRefresh();
    NotifyImeServerInputSchemeChanged();
    REQUIRE(PumpMainUntil([&] { return messages.size() >= 2; }, 2000ms));
    REQUIRE(messages[0].first == WM_APPLY_IME_CONFIG && messages[0].second == 1);
    REQUIRE(messages[1].first == WM_APPLY_IME_INPUT_SCHEME && messages[1].second == 0);
    SetImeServerWindowMessageSink({});

    // 设置 app 里：没有接收函数，同一条通知改走 Aux 通道，文本与参考实现的 Aux 管道一致。
    std::vector<std::wstring> received;
    REQUIRE(msime::mac::StartAuxListener([&](const std::wstring &message) { received.push_back(message); }));
    NotifyImeServerConfigChanged();
    NotifyImeServerCandidateSkinRefresh();
    REQUIRE(NotifyImeServerRestart());
    REQUIRE(PumpMainUntil([&] { return received.size() >= 3; }, 2000ms));
    REQUIRE(received[0] == L"ConfigChanged");
    REQUIRE(received[1] == L"CandidateSkinRefresh");
    REQUIRE(received[2] == L"RestartServer");
    msime::mac::StopAuxListener();
    // 没人监听时重启请求如实报告失败。
    REQUIRE(!NotifyImeServerStopForBackup());
}

// ---- 凭证加密 ---------------------------------------------------------------------------------
TEST_CASE(credential_protection_uses_keychain_key_and_detects_tampering)
{
    // 这个进程的 METASEQUOIA_IME_KEYCHAIN_PATH 指向测试自己的钥匙串文件（见 win_test_compat.h）。
    REQUIRE(std::getenv("METASEQUOIA_IME_KEYCHAIN_PATH") != nullptr);
    const std::string secret = "sk-钥匙串-0123456789-abcdefghijklmnopqrstuvwxyz";
    const auto first = CredentialProtection::Protect(secret);
    const auto second = CredentialProtection::Protect(secret);
    REQUIRE(first.has_value() && second.has_value());
    REQUIRE(first->rfind("keychain:", 0) == 0);
    // 每次随机 IV：同一明文两次加密结果不同。
    REQUIRE(*first != *second);
    REQUIRE_EQ(CredentialProtection::Unprotect(*first).value_or(""), secret);
    REQUIRE_EQ(CredentialProtection::Unprotect(*second).value_or(""), secret);
    REQUIRE_EQ(CredentialProtection::Unprotect(*CredentialProtection::Protect("")).value_or("x"), std::string());

    // 改密文中间（IV / 密文 / MAC 各一处）的一个字符，MAC 对不上，解不开。
    for (const size_t at : {std::string("keychain:").size() + 2, first->size() / 2, first->size() - 8})
    {
        std::string tampered = *first;
        tampered[at] = tampered[at] == 'A' ? 'B' : 'A';
        REQUIRE(!CredentialProtection::Unprotect(tampered).has_value());
    }
    REQUIRE(!CredentialProtection::Unprotect("keychain:").has_value());
    REQUIRE(!CredentialProtection::Unprotect("keychain:not base64!").has_value());
    // Windows 的 DPAPI 密文算已加密（不会被当成明文发出去），但这里解不开。
    REQUIRE(CredentialProtection::IsProtected("dpapi:AAAA"));
    REQUIRE(!CredentialProtection::Unprotect("dpapi:AAAA").has_value());
    REQUIRE(!CredentialProtection::IsProtected("sk-plain"));
}

// ---- 具名锁 -----------------------------------------------------------------------------------
TEST_CASE(named_mutex_is_reentrant_on_one_thread_and_exclusive_across_threads)
{
    msime::mac::NamedMutexLock outer("MetasequoiaIme.ctest.Lock", 1000);
    REQUIRE(outer);
    {
        msime::mac::NamedMutexLock inner("MetasequoiaIme.ctest.Lock", 0);
        REQUIRE(inner); // 同线程重入，与 Win32 互斥量一致
    }
    std::atomic<bool> other_got{true};
    std::thread([&] {
        msime::mac::NamedMutexLock other("MetasequoiaIme.ctest.Lock", 100);
        other_got = static_cast<bool>(other);
    }).join();
    REQUIRE(!other_got);
}

TEST_CASE(named_mutex_excludes_another_process_until_it_releases)
{
    const std::filesystem::path ready = TestTemp("named-lock-ready");
    std::error_code ec;
    std::filesystem::remove_all(ready, ec);
    const pid_t child = SpawnChild("hold-lock", ready.string());
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!std::filesystem::exists(ready) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(5ms);
    REQUIRE(std::filesystem::exists(ready));
    {
        msime::mac::NamedMutexLock busy("MetasequoiaIme.ctest.CrossProcessLock", 100);
        REQUIRE(!busy);
    }
    {
        msime::mac::NamedMutexLock eventually("MetasequoiaIme.ctest.CrossProcessLock", 5000);
        REQUIRE(eventually);
    }
    REQUIRE_EQ(WaitChild(child), 0);
    std::filesystem::remove_all(ready, ec);
}

TEST_CASE(single_instance_lock_reports_the_running_instance)
{
    msime::mac::SingleInstanceLock first("MetasequoiaIme.ctest.Single");
    REQUIRE(first.is_valid());
    REQUIRE(!first.already_running());
    msime::mac::SingleInstanceLock second("MetasequoiaIme.ctest.Single");
    REQUIRE(second.already_running());
}

// ---- 加密原语 ---------------------------------------------------------------------------------
TEST_CASE(crypto_primitives_match_known_vectors)
{
    using namespace msime::mac::crypto;
    REQUIRE_EQ(ToHex(Sha256("abc")), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    REQUIRE_EQ(ToHex(Md5("")), std::string("d41d8cd98f00b204e9800998ecf8427e"));
    REQUIRE_EQ(ToHex(Sha1("abc")), std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
    // RFC 4231 test case 2 / RFC 2202 test case 2.
    REQUIRE_EQ(ToHex(HmacSha256("Jefe", "what do ya want for nothing?")),
               std::string("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
    REQUIRE_EQ(ToHex(HmacSha1("Jefe", "what do ya want for nothing?")),
               std::string("effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"));

    Sha256Stream stream;
    stream.Update("a", 1);
    stream.Update("bc", 2);
    REQUIRE_EQ(ToHex(stream.Finish()), ToHex(Sha256("abc")));

    REQUIRE_EQ(Base64Encode(std::string_view("foobar")), std::string("Zm9vYmFy"));
    REQUIRE_EQ(Base64Encode(std::string_view("fo")), std::string("Zm8="));
    const auto decoded = Base64Decode("Zm9vYg==");
    REQUIRE(decoded.has_value());
    REQUIRE_EQ(std::string(decoded->begin(), decoded->end()), std::string("foob"));
    REQUIRE(!Base64Decode("Zm9=Yg==").has_value());
    REQUIRE(!Base64Decode("Zm9").has_value());
    // 非规范编码：Zm8= 的规范写法，最后一个字符的低位被改过。
    REQUIRE(Base64Decode("Zm8=").has_value());
    REQUIRE(!Base64Decode("Zm9=").has_value());
    REQUIRE(!Base64Decode("Zh==").has_value());

    std::uint8_t key[32] = {1, 2, 3};
    std::uint8_t iv[16] = {4, 5, 6};
    const std::string plain = "MetasequoiaIME 水杉";
    const auto cipher = Aes256CbcEncrypt(key, iv, reinterpret_cast<const std::uint8_t *>(plain.data()), plain.size());
    REQUIRE(cipher.has_value() && cipher->size() % 16 == 0);
    const auto back = Aes256CbcDecrypt(key, iv, cipher->data(), cipher->size());
    REQUIRE(back.has_value());
    REQUIRE_EQ(std::string(back->begin(), back->end()), plain);
}

// ---- 系统代理 ---------------------------------------------------------------------------------
TEST_CASE(system_proxy_prefers_https_then_http_and_ignores_socks)
{
    using NetworkProxy::PickHttpsProxyFromSystemSettings;
    msime::mac::SystemProxySettings settings;
    REQUIRE(PickHttpsProxyFromSystemSettings(settings).empty());
    settings.socks_enabled = true;
    settings.socks_host = "127.0.0.1";
    settings.socks_port = 1080;
    REQUIRE(PickHttpsProxyFromSystemSettings(settings).empty());
    settings.http_enabled = true;
    settings.http_host = "proxy.example.com";
    settings.http_port = 8080;
    REQUIRE_EQ(PickHttpsProxyFromSystemSettings(settings), std::string("proxy.example.com:8080"));
    settings.https_enabled = true;
    settings.https_host = "127.0.0.1";
    settings.https_port = 7890;
    REQUIRE_EQ(PickHttpsProxyFromSystemSettings(settings), std::string("127.0.0.1:7890"));
    // 关掉的项不算，即使地址还填着。
    settings.https_enabled = false;
    REQUIRE_EQ(PickHttpsProxyFromSystemSettings(settings), std::string("proxy.example.com:8080"));
    settings.http_host = "::1";
    settings.http_port = 3128;
    REQUIRE_EQ(PickHttpsProxyFromSystemSettings(settings), std::string("[::1]:3128"));
    // 读真实系统设置不应崩溃（结果取决于本机）。
    (void)NetworkProxy::SystemStaticProxy();
}

// ---- 剪贴板历史（只测存储，不碰系统剪贴板） ---------------------------------------------------
TEST_CASE(clipboard_history_store_keeps_newest_first_without_duplicates)
{
    const std::filesystem::path root = TestTemp("clipboard-history");
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    const char *previous = std::getenv("METASEQUOIA_IME_DATA_DIR");
    const std::string saved = previous ? previous : "";
    setenv("METASEQUOIA_IME_DATA_DIR", root.c_str(), 1);
    // 直接写开关，不走 SetEnabled：那会顺带启动剪贴板监视器，读到用户真实的剪贴板。
    {
        std::ofstream config(root / "config.toml", std::ios::binary | std::ios::trunc);
        config << "[utility]\nclipboard_history = true\n";
    }
    REQUIRE(ClipboardHistory::IsEnabled());

    ClipboardHistory::Clear();
    REQUIRE(ClipboardHistory::Load().empty());
    REQUIRE(ClipboardHistory::AddText(L"第一条"));
    REQUIRE(ClipboardHistory::AddText(L"second \"quoted\"\nline"));
    REQUIRE(ClipboardHistory::AddText(L"第一条"));
    auto items = ClipboardHistory::Load();
    REQUIRE_EQ(items.size(), static_cast<size_t>(2));
    REQUIRE(items[0] == L"第一条");
    REQUIRE(items[1] == L"second \"quoted\"\nline");
    REQUIRE(ClipboardHistory::RemoveText(L"第一条"));
    REQUIRE_EQ(ClipboardHistory::Load().size(), static_cast<size_t>(1));
    REQUIRE(std::filesystem::exists(ClipboardHistory::StorePath()));
    ClipboardHistory::Clear();
    REQUIRE(ClipboardHistory::Load().empty());

    if (previous)
        setenv("METASEQUOIA_IME_DATA_DIR", saved.c_str(), 1);
    else
        unsetenv("METASEQUOIA_IME_DATA_DIR");
    std::filesystem::remove_all(root, ec);
}

// ---- 资源与系统服务 ---------------------------------------------------------------------------
TEST_CASE(hanzi_pinyin_finds_its_dictionary_next_to_the_executable)
{
    REQUIRE(std::filesystem::exists(msime::mac::ResourceDirectory() / "dict"));
    const std::string annotated = HanziPinyin::Annotate("水杉");
    REQUIRE(!annotated.empty());
    REQUIRE(annotated.find("shu") != std::string::npos);
}

TEST_CASE(fonts_resolve_installed_families_and_measure_text)
{
    const auto families = msime::mac::fonts::SystemFontFamilies();
    REQUIRE(!families.empty());
    REQUIRE(std::find(families.begin(), families.end(), std::string("PingFang SC")) != families.end());
    REQUIRE_EQ(msime::mac::fonts::ResolveFamilyName("PingFang SC"), std::string("PingFang SC"));
    // 系统里没有的字体原样返回，不悄悄换成 Helvetica。
    REQUIRE_EQ(msime::mac::fonts::ResolveFamilyName("No Such Font 123"), std::string("No Such Font 123"));
    REQUIRE_EQ(ResolveSystemFontFamilyForCss("PingFang SC"), std::string("PingFang SC"));
    const double narrow = msime::mac::fonts::MeasureTextWidth(L"i", "PingFang SC", 16);
    const double wide = msime::mac::fonts::MeasureTextWidth(L"水杉输入法", "PingFang SC", 16);
    REQUIRE(narrow > 0 && wide > narrow * 5);
}

TEST_CASE(window_utils_keeps_rects_on_the_visible_screens)
{
    const MonitorCoordinates main = GetMainMonitorCoordinates();
    if (main.right <= main.left)
        return; // 没有屏幕（无头环境）
    REQUIRE(GetWindowScale(nullptr) == 1.0f);
    RECT inside{main.left + 10, main.top + 40, main.left + 110, main.top + 90};
    RECT unchanged = inside;
    REQUIRE(!KeepRectOnVisibleScreens(unchanged, ScreenArea::Monitor));
    REQUIRE(unchanged.left == inside.left && unchanged.top == inside.top);

    RECT outside{-100000, -100000, -99900, -99950};
    HMONITOR monitor = nullptr;
    REQUIRE(KeepRectOnVisibleScreens(outside, ScreenArea::WorkArea, &monitor));
    REQUIRE(outside.right - outside.left == 100 && outside.bottom - outside.top == 50);
    MonitorCoordinates area{};
    MonitorCoordinates work{};
    REQUIRE(GetMonitorAreasFromHandle(monitor, &area, &work));
    REQUIRE(outside.left >= work.left && outside.top >= work.top);
    REQUIRE(outside.right <= work.right && outside.bottom <= work.bottom);
}

namespace
{
struct ScopedTimezone
{
    bool hadPrevious = false;
    std::string previous;
    explicit ScopedTimezone(const char *zone)
    {
        if (const char *value = std::getenv("TZ"))
        {
            hadPrevious = true;
            previous = value;
        }
        setenv("TZ", zone, 1);
        tzset();
    }
    ~ScopedTimezone()
    {
        if (hadPrevious)
            setenv("TZ", previous.c_str(), 1);
        else
            unsetenv("TZ");
        tzset();
    }
};
} // namespace

TEST_CASE(stats_local_time_resolver_applies_system_timezone_and_dst)
{
    {
        // 固定 UTC+8：UTC 17:30 已经是本地次日 01:30，和参考实现 SystemTimeToTzSpecificLocalTime 一样落到次日桶。
        ScopedTimezone zone("CST-8");
        const auto instant = MsimeStats::TimeFromUtcParts(2026, 12, 20, 17, 30, 0);
        const auto local = MsimeStats::DefaultLocalTimeResolver(instant);
        REQUIRE_EQ(local.year, 2026);
        REQUIRE_EQ(local.month, 12);
        REQUIRE_EQ(local.day, 21);
        REQUIRE_EQ(local.hour, 1);

        FanyImeStatsEvent event;
        event.timestamp_utc_ft = MsimeStats::TimeToFiletime(instant);
        event.cjk = 3;
        MsimeStats::Accumulator accumulator;
        const auto batch = accumulator.Add({event});
        REQUIRE_EQ(batch.days.size(), static_cast<size_t>(1));
        REQUIRE_EQ(batch.days[0].day_key, 20261221);
        REQUIRE_EQ(batch.days[0].cjk, 3);
        REQUIRE_EQ(batch.hours.size(), static_cast<size_t>(1));
        REQUIRE_EQ(batch.hours[0].day_key, 20261221);
        REQUIRE_EQ(batch.hours[0].hour, 1);
    }
    {
        // 夏令时：同一 UTC 时刻在夏季/冬季分别按 UTC-4 / UTC-5 解释（Windows 时区转换同样含 DST）。
        ScopedTimezone zone("EST5EDT,M3.2.0,M11.1.0");
        const auto summer = MsimeStats::DefaultLocalTimeResolver(MsimeStats::TimeFromUtcParts(2026, 7, 1, 12, 0, 0));
        REQUIRE_EQ(summer.day, 1);
        REQUIRE_EQ(summer.hour, 8);
        const auto winter = MsimeStats::DefaultLocalTimeResolver(MsimeStats::TimeFromUtcParts(2026, 1, 15, 12, 0, 0));
        REQUIRE_EQ(winter.day, 15);
        REQUIRE_EQ(winter.hour, 7);
    }
}
