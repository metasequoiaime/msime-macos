// 输入链路端到端：假的 IMK 客户端 → 前端 TextService → 进程内传输 → server 线程 + worker 线程 → 真实引擎
// 与词库（ctest 先把本机词库克隆到构建目录，见 server/cmake/tests.cmake 的 input-pipeline 一节）。
// 断言：nihao+空格→你好、数字选词、翻页后选词、退格、Esc 取消、Shift 切英文、标点。
#include <CoreFoundation/CoreFoundation.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "core/text_service.h"
#include "config/ime_config.h"
#include "ime_service.h"
#include "ipc/event_listener.h"
#include "settings/settings_launcher.h"
#include "platform/mac/string_convert.h"

namespace
{
int g_failures = 0;
int g_checks = 0;

#define CHECK(cond, ...)                                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        ++g_checks;                                                                                                    \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            ++g_failures;                                                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                \
        }                                                                                                              \
    } while (0)

std::string U8(const std::wstring &s)
{
    return msime::text::WideToUtf8(s);
}

class FakeClient final : public TextClient
{
  public:
    std::wstring document;
    std::wstring marked;
    size_t markedCaret = 0;
    std::vector<std::wstring> commits;

    void SetMarkedText(const std::wstring &text, size_t caret) override
    {
        marked = text;
        markedCaret = caret;
    }
    void InsertText(const std::wstring &text) override
    {
        marked.clear();
        document += text;
        commits.push_back(text);
    }
    void ClearMarkedText() override
    {
        marked.clear();
    }
    bool CaretAnchor(int point[2]) override
    {
        point[0] = 200;
        point[1] = 300;
        return true;
    }
    std::wstring TextBeforeCaret(size_t count) override
    {
        return document.size() <= count ? document : document.substr(document.size() - count);
    }
    std::wstring TextAfterCaret(size_t) override
    {
        return {};
    }
    bool ReplaceTextBeforeCaret(size_t count, const std::wstring &replacement) override
    {
        if (count > document.size())
            return false;
        document.replace(document.size() - count, count, replacement);
        return true;
    }
    bool MoveCaret(int) override
    {
        return false;
    }
    std::string BundleIdentifier() override
    {
        return "com.example.fake";
    }
};

void Pump(double seconds)
{
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
}

bool PumpUntil(const std::function<bool()> &done, double timeoutSeconds = 5)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSeconds);
    while (!done())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        Pump(0.005);
    }
    return true;
}

KeyInput Key(UINT vk, WCHAR wch, bool shift = false)
{
    KeyInput k;
    k.kind = KeyInput::Kind::KeyDown;
    k.vk = vk;
    k.wch = wch;
    k.mods.shift = shift;
    static std::uint64_t t = 1000;
    k.timeMs = ++t;
    return k;
}

bool Press(TextService &service, UINT vk, WCHAR wch, bool shift = false)
{
    const bool eaten = service.HandleKey(Key(vk, wch, shift));
    KeyInput up = Key(vk, wch, shift);
    up.kind = KeyInput::Kind::KeyUp;
    service.HandleKey(up);
    return eaten;
}

void Type(TextService &service, const std::string &letters)
{
    for (const char ch : letters)
    {
        Press(service, static_cast<UINT>(ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch), static_cast<WCHAR>(ch));
    }
}

void Settle(TextService &service)
{
    PumpUntil([&] { return !service.HasPendingKeys(); });
    Pump(0.02);
}

void TapShift(TextService &service)
{
    KeyInput down;
    down.kind = KeyInput::Kind::ModifierDown;
    down.vk = VK_SHIFT;
    down.mods.shift = true;
    service.HandleKey(down);
    KeyInput up;
    up.kind = KeyInput::Kind::ModifierUp;
    up.vk = VK_SHIFT;
    service.HandleKey(up);
    Settle(service);
}

bool IsCjk(wchar_t ch)
{
    return ch >= 0x4E00 && ch <= 0x9FFF;
}
} // namespace

int main()
{
    ImeServiceOptions options;
    options.headless = true;
    options.background_services = false;
    options.aux_listener = false;
    if (!StartImeService(options))
    {
        std::printf("FAIL: StartImeService\n");
        return 1;
    }

    bool keyboardOpened = false, handwritingOpened = false;
    SetInProcessPanelHandlers(InProcessPanel::Keyboard, [&] { return keyboardOpened = true; }, {});
    SetInProcessPanelHandlers(InProcessPanel::Handwriting, [&] { return handwritingOpened = true; }, {});
    FanyNamedPipe::HandleAuxMessage(L"OpenKeyboardPanel");
    FanyNamedPipe::HandleAuxMessage(L"OpenHandwritingPanel");
    CHECK(PumpUntil([&] { return keyboardOpened && handwritingOpened; }));
    SetInProcessPanelHandlers(InProcessPanel::Keyboard, {}, {});
    SetInProcessPanelHandlers(InProcessPanel::Handwriting, {}, {});

    FakeClient client;
    {
        TextService service(&client);
        service.Activate();
        CHECK(PumpUntil([&] { return service.IsFocusSessionReady(); }));
        CHECK(service.IsImeOpen());

        // 1. nihao + 空格 → 你好
        Type(service, "nihao");
        Settle(service);
        CHECK(service.IsComposing());
        CHECK(service.KeystrokeBuffer() == L"nihao");
        CHECK(client.marked == L"nihao");
        Press(service, VK_SPACE, L' ');
        Settle(service);
        CHECK(!service.IsComposing());
        CHECK(!client.commits.empty() && client.commits.back() == L"你好");
        std::printf("space commit: %s\n", client.commits.empty() ? "" : U8(client.commits.back()).c_str());

        // 2. 数字选词
        Type(service, "shi");
        Settle(service);
        Press(service, '2', L'2');
        Settle(service);
        CHECK(!service.IsComposing());
        CHECK(!client.commits.empty() && !client.commits.back().empty() && IsCjk(client.commits.back()[0]));
        std::printf("digit 2 commit: %s\n", client.commits.empty() ? "" : U8(client.commits.back()).c_str());
        const std::wstring secondOnFirstPage = client.commits.empty() ? L"" : client.commits.back();

        // 3. 翻页（=）后再选第 1 个：与第一页的不同
        Type(service, "shi");
        Settle(service);
        Press(service, VK_OEM_PLUS, L'=');
        Settle(service);
        CHECK(service.IsComposing());
        Press(service, '1', L'1');
        Settle(service);
        CHECK(!service.IsComposing());
        CHECK(!client.commits.empty() && client.commits.back() != secondOnFirstPage && IsCjk(client.commits.back()[0]));
        std::printf("page 2 / 1 commit: %s\n", client.commits.empty() ? "" : U8(client.commits.back()).c_str());

        // 4. 退格与 Esc
        const size_t commitsBefore = client.commits.size();
        Type(service, "nihao");
        Settle(service);
        Press(service, VK_BACK, L'\b');
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"niha");
        CHECK(client.marked == L"niha");
        Press(service, VK_ESCAPE, 0x1B);
        Settle(service);
        CHECK(!service.IsComposing());
        CHECK(client.marked.empty());
        CHECK(client.commits.size() == commitsBefore);

        // 5. 标点：没有组合时「,」→「，」；有组合时「!」把首选连同「！」一起上屏
        //    （出厂配置 paging_comma_period = true：组合中的「.」是翻页键，不上屏）
        Press(service, VK_OEM_COMMA, L',');
        Settle(service);
        CHECK(!client.commits.empty() && client.commits.back() == L"，");
        Type(service, "nihao");
        Settle(service);
        Press(service, VK_OEM_PERIOD, L'.');
        Settle(service);
        CHECK(service.IsComposing());
        Press(service, VK_ESCAPE, 0x1B);
        Settle(service);
        Type(service, "nihao");
        Settle(service);
        Press(service, '1', L'!', true);
        Settle(service);
        CHECK(!client.commits.empty() && client.commits.back() == L"你好！");
        std::printf("punctuation commit: %s\n", client.commits.empty() ? "" : U8(client.commits.back()).c_str());

        // 6. Shift 单按切英文：字母交还宿主；再按一次回中文
        TapShift(service);
        CHECK(!service.IsImeOpen());
        const bool eatenInEnglish = Press(service, 'A', L'a');
        CHECK(!eatenInEnglish);
        TapShift(service);
        CHECK(service.IsImeOpen());
        // 组合中按 Shift：原始拼音上屏后切英文
        Type(service, "ni");
        Settle(service);
        TapShift(service);
        CHECK(!service.IsImeOpen());
        CHECK(!service.IsComposing());
        CHECK(!client.commits.empty() && client.commits.back() == L"ni");
        TapShift(service);
        CHECK(service.IsImeOpen());

        if (IsZhuyinDictionaryAvailable())
        {
            const auto previous = GetConfiguredInputSchemeName();
            CHECK(SetConfiguredInputScheme("zhuyin"));
            CHECK(GetConfiguredActiveInputScheme() == SchemeType::Zhuyin);
            Type(service, "su");
            CHECK(client.marked == L"ㄋㄧ");
            Type(service, "3cl3");
            CHECK(service.IsComposing());
            CHECK(client.marked == L"你好");
            CHECK(Press(service, VK_SPACE, L' '));
            CHECK(Press(service, VK_DOWN, 0));
            CHECK(Press(service, '1', L'1'));
            CHECK(Press(service, VK_RETURN, L'\r'));
            CHECK(!service.IsComposing());
            CHECK(!client.commits.empty() && client.commits.back() == L"你好");
            Type(service, "su");
            CHECK(Press(service, VK_BACK, L'\b'));
            CHECK(client.marked == L"ㄋ");
            CHECK(Press(service, VK_ESCAPE, 0x1b));
            CHECK(client.marked.empty());
            CHECK(!Press(service, '3', L'3'));
            CHECK(SetConfiguredInputScheme(previous));
            std::printf("zhuyin: su3cl3, list navigation, commit, backspace, cancel\n");
        }
        service.Deactivate();
        Pump(0.05);
    }
    StopImeService();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    std::printf("document: %s\n", U8(client.document).c_str());
    std::fflush(stdout);
    return g_failures == 0 ? 0 : 1;
}
