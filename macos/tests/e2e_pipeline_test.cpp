// 输入链路端到端：假的 IMK 客户端 → 前端 TextService → 进程内传输 → server 线程 + worker 线程 → 真实引擎
// 与词库（ctest 先把本机词库克隆到构建目录，见 server/cmake/tests.cmake 的 input-pipeline 一节）。
// 断言：nihao+空格→你好、数字选词、翻页后选词、退格、Esc 取消、Shift 切英文、标点、二三候选键、中英文间加空格、
// 离开时清除未选词的拼音。
#include <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <tuple>
#include <vector>

#include "core/text_service.h"
#include "imk/key_translation.h"
#include "imk/ime_mode_memory.h"
#include "imk/kitty_text_rewrite.h"
#include "config/ime_config.h"
#include "config/ime_config_internal.h"
#include "config/paging_helpcode_groups.h"
#include "engine/core/data_path.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "global/globals.h"
#include "window/ime_windows_internal.h"
#include "ipc/ipc.h"
#include "ime_service.h"
#include "ipc/event_listener.h"
#include "utils/ime_utils.h"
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
    std::wstring document; // 光标前的文字
    std::wstring after;    // 光标后的文字，只有 movable 时才会有
    bool movable = false;  // 宿主支持读光标两侧的文字并当场移动光标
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
    std::wstring TextAfterCaret(size_t count) override
    {
        return after.substr(0, count);
    }
    bool ReplaceTextBeforeCaret(size_t count, const std::wstring &replacement) override
    {
        if (count > document.size())
            return false;
        document.replace(document.size() - count, count, replacement);
        return true;
    }
    bool CanMoveCaret() override
    {
        return movable;
    }
    bool MoveCaret(int delta) override
    {
        return MoveCaretNow(delta);
    }
    bool MoveCaretNow(int delta) override
    {
        if (!movable || (delta < 0 ? document.size() : after.size()) < static_cast<size_t>(std::abs(delta)))
            return false;
        for (; delta < 0; ++delta)
        {
            after.insert(after.begin(), document.back());
            document.pop_back();
        }
        for (; delta > 0; --delta)
        {
            document.push_back(after.front());
            after.erase(after.begin());
        }
        return true;
    }
    void ResetDocument()
    {
        document.clear();
        after.clear();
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

bool PressMac(TextService &service, std::uint16_t code, char16_t ch, bool shift = false)
{
    RawKeyEvent event;
    event.modifierFlags = shift ? RawModifierFlag::kShift : 0;
    event.macKeyCode = code;
    event.characters = event.charactersIgnoringModifiers = std::u16string(1, ch);
    KeyInput key;
    if (!TranslateRawKeyEvent(event, &key))
        return false;
    const bool eaten = service.HandleKey(key);
    event.type = RawKeyEvent::Type::KeyUp;
    if (TranslateRawKeyEvent(event, &key))
        service.HandleKey(key);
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

int RunPipeline(bool checkReload)
{
    CHECK(msime::imk::IsKittyBundleIdentifier("net.kovidgoyal.kitty"));
    CHECK(!msime::imk::IsKittyBundleIdentifier("com.apple.Terminal"));
    CHECK((msime::imk::BuildKittyDeleteRewriteText(L'。') == std::wstring(L" \x7f\x7f。")));
    {
        msime::imk::ImeModeMemory memory;
        CHECK(!memory.Recall("a", false).has_value());
        CHECK(!memory.Recall("a", true).has_value());
        memory.Remember("a", false);
        CHECK(memory.Recall("a", false) == std::optional<bool>(false));
        CHECK(!memory.Recall("b", false).has_value());
        CHECK(memory.Recall("b", true) == std::optional<bool>(false));
        memory.Remember("b", true);
        CHECK(memory.Recall("a", false) == std::optional<bool>(false));
        CHECK(memory.Recall("a", true) == std::optional<bool>(true));
        memory.ForgetApp("a");
        CHECK(!memory.Recall("a", false).has_value());
        CHECK(memory.Recall("b", false) == std::optional<bool>(true));
        memory.Clear();
        CHECK(!memory.Recall("b", false).has_value());
        CHECK(!memory.Recall("b", true).has_value());
    }
    if (!std::getenv("METASEQUOIA_IME_CONFIG_DIR") || !std::getenv("METASEQUOIA_IME_DATA_DIR"))
        return 2;
    ImeServiceOptions options;
    options.headless = !checkReload;
    options.background_services = false;
    options.aux_listener = false;
    if (!StartImeService(options))
    {
        std::printf("FAIL: StartImeService\n");
        return 1;
    }

    if (checkReload)
    {
        FakeClient client;
        {
            TextService service(&client);
            service.Activate();
            CHECK(PumpUntil([&] { return service.IsFocusSessionReady(); }));
            // Write only the file, as the separate settings process would. Wait for the
            // candidate window to reload it and the worker to reach the active front end.
            for (bool enabled : {true, false, true})
            {
                CHECK(ime_config_detail::WriteConfiguredValues({{"helpcode", "quanpin_helpcode", "true"},
                    {"helpcode", "paging_helpcode_minus_equal", enabled ? "true" : "false"}}));
                FanyNamedPipe::HandleAuxMessage(L"ConfigChanged");
                const unsigned expected = enabled ? FanyImePagingHelpcode::kMinusEqual : 0u;
                CHECK(PumpUntil([&] { return GetConfiguredPagingHelpcodeActiveGroups() == expected; }));
                Type(service, "ni");
                Settle(service);
                CHECK(PressMac(service, 0x18, u'='));
                Type(service, "re");
                Settle(service);
                CHECK(service.KeystrokeBuffer() == (enabled ? L"ni|re" : L"nire"));
                Press(service, VK_ESCAPE, 0x1B);
                Settle(service);
            }
            CHECK(!SetConfiguredWubiSchema("unknown"));
            CHECK(GetConfiguredFrequencyAdjustment().wubi_mode == "disabled");
            CHECK(ime_config_detail::WriteConfiguredValue("frequency_adjustment", "wubi_mode", "\"pin\""));
            for (const auto &[schema, keys, word] : std::vector<std::tuple<std::string, std::string, std::wstring>>{
                     {"wubi98", "kg", L"号"}, {"wubixsj", "ent", L"力"}, {"wubi86", "khk", L"中"}})
            {
                CHECK(ime_config_detail::WriteConfiguredValues({{"input", "schema", "\"wubi\""},
                    {"input", "wubi_schema", "\"" + schema + "\""}}));
                FanyNamedPipe::HandleAuxMessage(L"ConfigChanged");
                CHECK(PumpUntil([&] { return GetConfiguredWubiSchema() == schema; }));
                Type(service, keys);
                Settle(service);
                CHECK(PumpUntil([&] {
                    const auto page = Global::LoadCandidatePageSnapshot();
                    return !page->page_words.empty() && page->page_words.front() == word;
                }));
                Press(service, VK_SPACE, L' ');
                Settle(service);
                CHECK(!client.commits.empty() && client.commits.back() == word);
                if (schema == "wubi98")
                {
                    CHECK(GetConfiguredFrequencyAdjustment().wubi_mode == "pin");
                    Type(service, keys);
                    Settle(service);
                    Press(service, '2', L'2');
                    Settle(service);
                    CHECK(!client.commits.empty() && client.commits.back() == L"吴");
                }
            }
            CHECK(GetConfiguredFrequencyAdjustment().japanese_mode == "promote");
            CHECK(ime_config_detail::WriteConfiguredValues({{"input", "mode", "\"japanese\""},
                {"frequency_adjustment", "japanese_mode", "\"pin\""}}));
            FanyNamedPipe::HandleAuxMessage(L"ConfigChanged");
            CHECK(PumpUntil([&] { return service.IsJapaneseMode() &&
                                        GetConfiguredFrequencyAdjustment().japanese_mode == "pin"; }));
            Type(service, "hashi");
            Settle(service);
            CHECK(PumpUntil([] {
                const auto page = Global::LoadCandidatePageSnapshot();
                return page->page_words.size() >= 2 && std::find(page->page_words.begin(), page->page_words.end(),
                                                               L"はし") != page->page_words.end();
            }));
            const auto japanese = Global::LoadCandidatePageSnapshot();
            std::printf("Japanese input: %s (%zu candidates)\n", U8(service.KeystrokeBuffer()).c_str(), japanese->page_words.size());
            if (japanese->page_words.size() >= 2)
            {
                const auto chosen = japanese->page_words[1];
                std::printf("Japanese ranking: %s -> %s\n", U8(japanese->page_words.front()).c_str(), U8(chosen).c_str());
                CHECK(Press(service, '2', L'2'));
                Settle(service);
                CHECK(!client.commits.empty() && client.commits.back() == chosen);
                CHECK(PumpUntil([&] {
                    const auto entries = user_dictionary::japanese_entries(user_dictionary::default_user_db_path(), "はし");
                    return std::any_of(entries.begin(), entries.end(), [&](const auto &entry) {
                        return !entry.deleted && entry.word == U8(chosen);
                    });
                }));
                Type(service, "hashi");
                Settle(service);
                CHECK(PumpUntil([&] {
                    const auto ranked = Global::LoadCandidatePageSnapshot();
                    return !ranked->page_words.empty() && ranked->page_words.front() == chosen;
                }));
                using Action = FanyNamedPipe::CandidateUiAction;
                const auto applyAction = [&](Action action, int index, int position, const std::wstring &first) {
                    const auto generation = Global::LoadCandidatePageSnapshot()->generation;
                    FanyNamedPipe::EnqueueCandidateUiAction(action, index, position);
                    return PumpUntil([&] {
                        const auto page = Global::LoadCandidatePageSnapshot();
                        return page->generation > generation && !page->page_words.empty() && page->page_words.front() == first;
                    });
                };
                const auto original = japanese->page_words.front();
                CHECK(applyAction(Action::FixPosition, 2, 1, original));
                CHECK(applyAction(Action::ClearPosition, 1, 0, chosen));
                CHECK(applyAction(Action::Pin, 2, 0, original));
                CHECK(applyAction(Action::Delete, 1, 0, chosen));
                const auto remaining = Global::LoadCandidatePageSnapshot();
                CHECK(std::find(remaining->page_words.begin(), remaining->page_words.end(), original) == remaining->page_words.end());
                Press(service, VK_ESCAPE, 0x1B);
                Settle(service);
            }
            CHECK(PumpUntil([] { return ime_windows_detail::g_is_ime_active; }));
            service.Deactivate();
        }
        // 从菜单栏切到别的输入法：控制器先挂起并释放，通知后到。只挂起时工具栏保留，通知到了才收起
        // （看激活标志：工具栏窗口本身还受前台应用影响，测试里不稳定）。
        Pump(0.2);
        CHECK(ime_windows_detail::g_is_ime_active);
        FanyNamedPipe::NotifyInputMethodDeselected();
        CHECK(PumpUntil([] { return !ime_windows_detail::g_is_ime_active; }));
        {
            // 切回来照常显示。
            TextService service(&client);
            service.Activate();
            CHECK(PumpUntil([] { return ime_windows_detail::g_is_ime_active; }));
            service.Deactivate();
            Pump(0.05);
        }
        StopImeService();
        std::printf("Live config: %d checks, %d failures\n", g_checks, g_failures);
        return g_failures ? 1 : 0;
    }

    bool keyboardOpened = false, handwritingOpened = false;
    SetInProcessPanelHandlers(InProcessPanel::Keyboard, [&] { return keyboardOpened = true; }, {});
    SetInProcessPanelHandlers(InProcessPanel::Handwriting, [&] { return handwritingOpened = true; }, {});
    FanyNamedPipe::HandleAuxMessage(L"OpenKeyboardPanel");
    FanyNamedPipe::HandleAuxMessage(L"OpenHandwritingPanel");
    CHECK(PumpUntil([&] { return keyboardOpened && handwritingOpened; }));
    SetInProcessPanelHandlers(InProcessPanel::Keyboard, {}, {});
    SetInProcessPanelHandlers(InProcessPanel::Handwriting, {}, {});

    // The test fixture supplies a fresh configuration and a private copy of the dictionaries.
    CHECK(GetConfiguredPagingHelpcodeActiveGroups() == 0);
    CHECK(SetConfiguredQuanpinHelpcodeEnabled(true));
    CHECK(SetConfiguredQuanpinHelpcodeSchema("ziranma"));
    CHECK(SetConfiguredShowQuanpinHelpcodeInCandidateWindow(true));
    for (const auto &group : FanyImePagingHelpcode::kSettings)
        CHECK(SetConfiguredPagingHelpcodeGroup(group.bit, true));
    CHECK(!(GetConfiguredPagingHelpcodeActiveGroups() & FanyImePagingHelpcode::kBrackets));
    CHECK(SetConfiguredPagingBracketsEnabled(true));
    CHECK(GetConfiguredPagingHelpcodeActiveGroups() == FanyImePagingHelpcode::kAllGroups);

    FakeClient client;
    {
        TextService service(&client);
        service.Activate();
        CHECK(PressMac(service, 0x2B, u','));
        CHECK(client.commits.size() == 1 && client.commits.back() == L"，");
        CHECK(PumpUntil([&] { return service.IsFocusSessionReady(); }));
        CHECK(client.commits.size() == 1);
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

        // English candidate mode appends a space only for candidate selection, never raw Enter.
        const auto toggleEnglishCandidates = [&] {
            auto key = Key('E', L'E', true);
            key.mods.ctrl = true;
            CHECK(service.HandleKey(key));
            key.kind = KeyInput::Kind::KeyUp;
            service.HandleKey(key);
            Settle(service);
        };
        toggleEnglishCandidates();
        CHECK(GetConfiguredEnglishCommitWithSpace());
        for (bool enabled : {true, false, true})
        {
            CHECK(SetConfiguredEnglishCommitWithSpace(enabled));
            Type(service, "hello");
            Settle(service);
            const auto count = client.commits.size();
            CHECK(enabled ? Press(service, VK_SPACE, L' ') : Press(service, '1', L'1'));
            Settle(service);
            CHECK(client.commits.size() == count + 1);
            CHECK(!client.commits.empty() && client.commits.back() == (enabled ? L"hello " : L"hello"));
        }
        // 候选还在后台查时就按空格、数字或标点，也要把打的词上屏，不能把键吞掉。
        for (const auto &[vk, ch, expected] : {std::tuple{static_cast<UINT>(VK_SPACE), L' ', L"hello "},
                                               std::tuple{static_cast<UINT>('1'), L'1', L"hello "},
                                               std::tuple{static_cast<UINT>(VK_OEM_2), L'?', L"hello"}})
        {
            client.ResetDocument();
            Type(service, "hello");
            CHECK(Press(service, vk, ch, ch == L'?'));
            Settle(service);
            std::printf("english quick commit %c: [%s]\n", static_cast<char>(ch), U8(client.document).c_str());
            CHECK(client.document.starts_with(expected));
            CHECK(!service.IsComposing());
        }
        Type(service, "hello");
        Settle(service);
        CHECK(Press(service, VK_RETURN, L'\r'));
        Settle(service);
        CHECK(!client.commits.empty() && client.commits.back() == L"hello");
        toggleEnglishCandidates();

        // 2. 数字选词
        Type(service, "shi");
        Settle(service);
        Press(service, '2', L'2');
        Settle(service);
        CHECK(!service.IsComposing());
        CHECK(!client.commits.empty() && !client.commits.back().empty() && IsCjk(client.commits.back()[0]));
        std::printf("digit 2 commit: %s\n", client.commits.empty() ? "" : U8(client.commits.back()).c_str());
        const std::wstring secondOnFirstPage = client.commits.empty() ? L"" : client.commits.back();

        // 2b. 数字 0 不对应任何候选：组合原样保留，不上屏也不清空预编辑。小键盘 0 同。
        for (const auto zero : {static_cast<UINT>('0'), static_cast<UINT>(VK_NUMPAD0)})
        {
            Type(service, "shi");
            Settle(service);
            const auto commitsBeforeZero = client.commits.size();
            CHECK(Press(service, zero, L'0'));
            Settle(service);
            CHECK(service.IsComposing());
            CHECK(service.KeystrokeBuffer() == L"shi");
            CHECK(client.commits.size() == commitsBeforeZero);
            Press(service, VK_ESCAPE, 0x1B);
            Settle(service);
        }

        // 2c. 空格选词的回复还没到就按数字：数字不能越过候选先进文档。
        {
            Type(service, "ni");
            Settle(service);
            const auto commitsBefore = client.commits.size();
            CHECK(Press(service, VK_SPACE, L' '));
            CHECK(Press(service, '1', L'1'));
            Settle(service);
            CHECK(client.commits.size() == commitsBefore + 2);
            CHECK(!client.commits.empty() && client.commits.back() == L"1");
            CHECK(!service.IsComposing());
        }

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

        // Paging should only rewrite letters after an actual page change. Check both
        // the client's buffer and the server's published page after undoing two letters.
        for (const auto [code, ch] : std::vector<std::pair<std::uint16_t, char16_t>>{
                 {0x18, u'='}, {0x2F, u'.'}, {0x1E, u']'}, {0x30, u'\t'}, {0x79, 0xF72D}})
        {
            Type(service, "ni");
            Settle(service);
            CHECK(PressMac(service, code, ch));
            Settle(service);
            const auto before = Global::LoadCandidatePageSnapshot();
            CHECK(before->page_index == 1);
            Type(service, "re");
            Settle(service);
            std::printf("paging key 0x%x: %s\n", code, U8(service.KeystrokeBuffer()).c_str());
            CHECK(service.KeystrokeBuffer() == L"ni|re");
            const auto filtered = Global::LoadCandidatePageSnapshot();
            CHECK(!filtered->page_words.empty() && filtered->page_words.front() == L"你");
            Press(service, VK_BACK, L'\b');
            Settle(service);
            CHECK(service.KeystrokeBuffer() == L"ni|r");
            Press(service, VK_BACK, L'\b');
            Settle(service);
            CHECK(service.KeystrokeBuffer() == L"ni");
            const auto after = Global::LoadCandidatePageSnapshot();
            CHECK(!filtered->page_views.empty() && filtered->page_views.front().annotation == "(RE)");
            CHECK(after->page_words == before->page_words);
            CHECK(after->page_index == before->page_index);
            CHECK(after->selected_index_in_page == before->selected_index_in_page);
            Press(service, VK_ESCAPE, 0x1B);
            Settle(service);
        }
        Type(service, "ni");
        Settle(service);
        Press(service, VK_OEM_PLUS, L'=');
        Press(service, VK_OEM_MINUS, L'-');
        Type(service, "hao");
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"nihao");
        Press(service, VK_ESCAPE, 0x1B);
        Settle(service);

        // Each previous-page key should arm the same filter when returning from
        // page three to page two. AppKit sends NSBackTabCharacter for Shift+Tab.
        for (const auto [code, ch] : std::vector<std::pair<std::uint16_t, char16_t>>{
                 {0x1B, u'-'}, {0x2B, u','}, {0x21, u'['}, {0x30, 0x19}, {0x74, 0xF72C}})
        {
            Type(service, "ni");
            Settle(service);
            CHECK(PressMac(service, 0x18, u'='));
            CHECK(PressMac(service, 0x18, u'='));
            Settle(service);
            CHECK(Global::LoadCandidatePageSnapshot()->page_index == 2);
            CHECK(PressMac(service, code, ch, code == 0x30));
            Settle(service);
            CHECK(Global::LoadCandidatePageSnapshot()->page_index == 1);
            Type(service, "re");
            Settle(service);
            CHECK(service.KeystrokeBuffer() == L"ni|re");
            Press(service, VK_ESCAPE, 0x1B);
            Settle(service);
        }

        // A nonzero highlight must survive rapid filtering and deletion, including a second attempt.
        Type(service, "ni");
        Settle(service);
        Press(service, VK_OEM_PLUS, L'=');
        Press(service, VK_DOWN, 0);
        Settle(service);
        const auto highlighted = Global::LoadCandidatePageSnapshot();
        CHECK(highlighted->page_index == 1 && highlighted->selected_index_in_page == 1);
        Type(service, "re");
        Press(service, VK_BACK, L'\b');
        Press(service, VK_BACK, L'\b');
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"ni");
        const auto restored = Global::LoadCandidatePageSnapshot();
        CHECK(restored->page_index == 1 && restored->selected_index_in_page == 1);
        Type(service, "r");
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"ni|r");
        Press(service, VK_ESCAPE, 0x1B);
        Settle(service);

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
        // kitty decides whether to forward the raw key before the next run loop turn.
        const auto beforePunctuation = client.commits.size();
        CHECK(PressMac(service, 0x2B, u','));
        CHECK(client.commits.size() == beforePunctuation + 1 && client.commits.back() == L"，");
        CHECK(PressMac(service, 0x2F, u'.'));
        CHECK(client.commits.size() == beforePunctuation + 2 && client.commits.back() == L"。");
        CHECK(PressMac(service, 0x2C, u'?', true));
        CHECK(client.commits.size() == beforePunctuation + 3 && client.commits.back() == L"？");
        Settle(service);
        CHECK(client.commits.size() == beforePunctuation + 3);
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

        // 5a. 混输英文和中文在同一帧出现：按键后的第一页就有它，不等混输线程。
        {
            CHECK(SetConfiguredMixedCandidatesEnabled(true));
            const bool english = GetConfiguredEnglishCandidatesEnabled();
            const int minChars = GetConfiguredEnglishMixedInputMinChars();
            CHECK(SetConfiguredEnglishCandidatesEnabled(true));
            CHECK(SetConfiguredEnglishMixedInputMinChars(2));
            for (const std::string word : {"ok", "git", "web"})
            {
                Type(service, word.substr(0, word.size() - 1));
                Settle(service);
                Pump(0.1); // 上一键的混输结果先落定。
                const auto before = Global::LoadCandidatePageSnapshot()->generation;
                Type(service, word.substr(word.size() - 1));
                Global::CandidatePageSnapshotPtr first;
                CHECK(PumpUntil([&] {
                    first = Global::LoadCandidatePageSnapshot();
                    return first->generation > before;
                }));
                CHECK(std::any_of(first->page_words.begin(), first->page_words.end(), [&](const std::wstring &shown) {
                    return U8(shown) == word;
                }));
                Press(service, VK_ESCAPE, 0x1B);
                Settle(service);
            }
            CHECK(SetConfiguredEnglishMixedInputMinChars(minChars));
            CHECK(SetConfiguredEnglishCandidatesEnabled(english));
        }

        // 5b. 符号混输与 S 模式（others.db 的 symbol_code）
        {
            CHECK(SetConfiguredMixedCandidatesEnabled(true));
            CHECK(SetConfiguredSymbolMixedInputEnabled(true));
            CHECK(SetConfiguredSymbolModeEnabled(true));
            Type(service, "alpha");
            Settle(service);
            CHECK(PumpUntil([] {
                const auto page = Global::LoadCandidatePageSnapshot();
                return std::any_of(page->page_words.begin(), page->page_words.end(),
                                   [](const std::wstring &word) { return word == L"α"; });
            }));
            std::printf("symbol mixed input: %s\n",
                        Global::LoadCandidatePageSnapshot()->page_words.empty()
                            ? ""
                            : U8(Global::LoadCandidatePageSnapshot()->page_words.back()).c_str());
            Press(service, VK_ESCAPE, 0x1B);
            Settle(service);
            const size_t symbolCommits = client.commits.size();
            Press(service, 'S', L'S', true);
            Settle(service);
            CHECK(service.IsComposing());
            Type(service, "xl");
            Settle(service);
            CHECK(PumpUntil([] {
                const auto page = Global::LoadCandidatePageSnapshot();
                return !page->page_words.empty() && page->page_words.front() == L"α";
            }));
            Press(service, VK_SPACE, L' ');
            Settle(service);
            CHECK(client.commits.size() == symbolCommits + 1 && client.commits.back() == L"α");
            std::printf("symbol S mode: %s\n", client.commits.empty() ? "" : U8(client.commits.back()).c_str());
        }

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

        // 7. 二三候选键：; 与 '、左右 Shift、左右 Ctrl。Server 按方案算出生效的键经 CandidateSelectKeysChanged 发给
        //    前端；全拼的单引号默认仍是隔音符，另开 quanpin_quote_selects_third 才选第三候选。
        {
            const auto pushSelectKeys = [&] {
                BroadcastToTsfWorkerThreadViaNamedpipe(
                    Global::DataFromServerMsgTypeToTsfWorkerThread::CandidateSelectKeysChanged,
                    FormatCandidateSelectKeysWorkerPayload());
                Pump(0.05);
            };
            const auto pageWord = [](size_t index) {
                const auto page = Global::LoadCandidatePageSnapshot();
                return index < page->page_words.size() ? page->page_words[index] : std::wstring();
            };
            const auto tapModifier = [&](UINT vk, bool right) {
                KeyInput down;
                down.kind = KeyInput::Kind::ModifierDown;
                down.vk = vk;
                down.rightSide = right;
                down.mods.shift = vk == VK_SHIFT;
                down.mods.ctrl = vk == VK_CONTROL;
                down.mods.rightShift = right && vk == VK_SHIFT;
                down.mods.rightCtrl = right && vk == VK_CONTROL;
                service.HandleKey(down);
                KeyInput up;
                up.kind = KeyInput::Kind::ModifierUp;
                up.vk = vk;
                up.rightSide = right;
                service.HandleKey(up);
                Settle(service);
            };
            CHECK(SetConfiguredSecondThirdSemicolonQuote(true));
            CHECK(SetConfiguredSecondThirdShift(true));
            CHECK(SetConfiguredSecondThirdCtrl(true));
            pushSelectKeys();
            Type(service, "shi");
            Settle(service);
            std::wstring expected = pageWord(1);
            CHECK(PressMac(service, 0x29, u';'));
            Settle(service);
            CHECK(!service.IsComposing());
            CHECK(!expected.empty() && !client.commits.empty() && client.commits.back() == expected);
            // 全拼没开单引号选词：单引号仍是隔音符。
            Type(service, "xi");
            Settle(service);
            CHECK(PressMac(service, 0x27, u'\''));
            Type(service, "an");
            Settle(service);
            CHECK(service.KeystrokeBuffer() == L"xi'an");
            Press(service, VK_ESCAPE, 0x1B);
            Settle(service);
            CHECK(SetConfiguredQuanpinQuoteSelectsThird(true));
            pushSelectKeys();
            Type(service, "shi");
            Settle(service);
            expected = pageWord(2);
            CHECK(PressMac(service, 0x27, u'\''));
            Settle(service);
            CHECK(!expected.empty() && !client.commits.empty() && client.commits.back() == expected);
            // 左 Shift 选第二、右 Shift 选第三，有输入时不再切换中英文。
            for (const bool right : {false, true})
            {
                Type(service, "shi");
                Settle(service);
                expected = pageWord(right ? 2 : 1);
                tapModifier(VK_SHIFT, right);
                CHECK(service.IsImeOpen());
                CHECK(!service.IsComposing());
                CHECK(!expected.empty() && !client.commits.empty() && client.commits.back() == expected);
            }
            for (const bool right : {false, true})
            {
                Type(service, "shi");
                Settle(service);
                expected = pageWord(right ? 2 : 1);
                tapModifier(VK_CONTROL, right);
                CHECK(service.IsImeOpen());
                CHECK(!expected.empty() && !client.commits.empty() && client.commits.back() == expected);
            }
            // 没有输入时 Shift 照旧切换中英文。
            tapModifier(VK_SHIFT, false);
            CHECK(!service.IsImeOpen());
            tapModifier(VK_SHIFT, false);
            CHECK(service.IsImeOpen());
            CHECK(SetConfiguredSecondThirdSemicolonQuote(false));
            CHECK(SetConfiguredSecondThirdShift(false));
            CHECK(SetConfiguredSecondThirdCtrl(false));
            CHECK(SetConfiguredQuanpinQuoteSelectsThird(false));
            pushSelectKeys();
            std::printf("second/third candidate keys: ; ' Shift Ctrl\n");
        }

        // 8. 中英文间加空格：上屏文字与光标前的文字之间，汉字挨着英文字母或数字时补一个空格。
        {
            CHECK(SetConfiguredChineseAsciiSpacing(true));
            BroadcastToTsfWorkerThreadViaNamedpipe(
                Global::DataFromServerMsgTypeToTsfWorkerThread::ChineseAsciiSpacingChanged,
                FormatChineseAsciiSpacingWorkerPayload());
            Pump(0.05);
            client.document += L"Python";
            Type(service, "nihao");
            Settle(service);
            Press(service, VK_SPACE, L' ');
            Settle(service);
            CHECK(!client.commits.empty() && client.commits.back() == L" 你好");
            Type(service, "nihao");
            Settle(service);
            Press(service, VK_SPACE, L' ');
            Settle(service);
            CHECK(!client.commits.empty() && client.commits.back() == L"你好");
            std::printf("chinese/ascii spacing: %s\n", U8(client.document.substr(client.document.size() - 11)).c_str());
        }

        // 9. 离开时清除未选词的拼音：宿主结束组合（commitComposition）时，开着就删掉拼音，关着拼音原样留下
        //    （不补空格）。
        {
            for (const bool discard : {true, false})
            {
                CHECK(SetConfiguredDiscardSpellingOnBlurEnabled(discard));
                BroadcastToTsfWorkerThreadViaNamedpipe(
                    Global::DataFromServerMsgTypeToTsfWorkerThread::DiscardSpellingOnBlurChanged,
                    discard ? L"1" : L"0");
                Pump(0.05);
                const size_t before = client.commits.size();
                Type(service, "nihao");
                Settle(service);
                CHECK(client.marked == L"nihao");
                service.CommitComposition();
                Settle(service);
                CHECK(!service.IsComposing());
                CHECK(client.marked.empty());
                CHECK(client.commits.size() == before + (discard ? 0u : 1u));
                CHECK(discard || client.commits.back() == L"nihao");
                Type(service, "ni");
                Settle(service);
                CHECK(service.KeystrokeBuffer() == L"ni");
                Press(service, VK_ESCAPE, 0x1B);
                Settle(service);
            }
            CHECK(SetConfiguredChineseAsciiSpacing(false));
            BroadcastToTsfWorkerThreadViaNamedpipe(
                Global::DataFromServerMsgTypeToTsfWorkerThread::ChineseAsciiSpacingChanged,
                FormatChineseAsciiSpacingWorkerPayload());
            Pump(0.05);
        }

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
            // Tab 整页翻：同一个数字键在第二页选到的字与 Shift+Tab 翻回第一页后选到的不同。
            const auto pick = [&](bool turnBack) {
                Type(service, "g4");
                CHECK(Press(service, VK_SPACE, L' '));
                CHECK(Press(service, VK_TAB, L'\t'));
                if (turnBack)
                    CHECK(Press(service, VK_TAB, L'\t', true));
                CHECK(Press(service, '1', L'1'));
                const auto text = client.marked;
                CHECK(!text.empty());
                CHECK(Press(service, VK_RETURN, L'\r'));
                return text;
            };
            CHECK(pick(true) != pick(false));
            CHECK(!service.IsComposing());
            Type(service, "su");
            CHECK(Press(service, VK_BACK, L'\b'));
            CHECK(client.marked == L"ㄋ");
            CHECK(Press(service, VK_ESCAPE, 0x1b));
            CHECK(client.marked.empty());
            CHECK(!Press(service, '3', L'3'));
            CHECK(SetConfiguredInputScheme(previous));
            std::printf("zhuyin: su3cl3, list navigation, commit, backspace, cancel\n");
        }
        // Switch schemes through the same worker queue used by the menu.
        const auto reload = [&] {
            FanyNamedPipe::EnqueueReloadInputSessionTask();
            BroadcastConfiguredInputModeState();
            Pump(0.1);
        };
        const auto cancel = [&] {
            Press(service, VK_ESCAPE, 0x1B);
            Settle(service);
        };

        // 日语：行内 / 候选窗预编辑样式（各自独立）、按假名移动删除、JIS 假名直输、Ctrl+Shift+R 切换。
        {
            using namespace FanyImeTemporaryJapanese;
            const auto policyReaches = [&](japanese::PreeditStyle style, Policy bits) {
                return PumpUntil([&] {
                    const Policy policy = service.TemporaryJapanesePolicy();
                    return InlineStyle(policy) == style && (policy & (JisKana | EditByKana)) == bits;
                });
            };
            CHECK(SetConfiguredInputMode("japanese"));
            reload();
            CHECK(PumpUntil([&] { return service.IsJapaneseMode(); }));
            CHECK(policyReaches(japanese::PreeditStyle::Kana, EditByKana));
            Type(service, "kana");
            Settle(service);
            CHECK(service.KeystrokeBuffer() == L"kana");
            CHECK(client.marked == L"かな");
            // 行内预编辑在本地排版，不等 server；候选窗预编辑要等 server 处理完这几键。
            CHECK(PumpUntil([] { return GetPreeditWithCaretMarker() == L"かな\uE000"; }));
            // 按假名删除：退格删掉整个「な」（两个按键）。
            Press(service, VK_BACK, L'\b');
            Settle(service);
            CHECK(service.KeystrokeBuffer() == L"ka");
            CHECK(client.marked == L"か");
            cancel();

            CHECK(SetConfiguredJapanesePreeditStyle(false, "raw"));
            CHECK(SetConfiguredJapanesePreeditStyle(true, "segmented"));
            CHECK(!SetConfiguredJapanesePreeditStyle(true, "romaji"));
            CHECK(SetConfiguredJapaneseEditByKana(false));
            reload();
            CHECK(policyReaches(japanese::PreeditStyle::Raw, 0));
            Type(service, "kana");
            Settle(service);
            CHECK(client.marked == L"kana");
            CHECK(PumpUntil([] { return GetPreeditWithCaretMarker() == L"ka'na\uE000"; }));
            Press(service, VK_BACK, L'\b');
            Settle(service);
            CHECK(service.KeystrokeBuffer() == L"kan");
            cancel();
            CHECK(SetConfiguredJapanesePreeditStyle(false, "kana"));
            CHECK(SetConfiguredJapanesePreeditStyle(true, "kana"));
            CHECK(SetConfiguredJapaneseEditByKana(true));

            // 与参考实现 v0.16 对齐的日语按键。
            reload();
            CHECK(policyReaches(japanese::PreeditStyle::Kana, EditByKana));
            client.movable = true;
            // 回车上屏行内显示的假名；F6–F9 分别是平假名、片假名、半角片假名、全角罗马字。
            for (const auto &[vk, text] : std::vector<std::pair<UINT, std::wstring>>{
                     {VK_RETURN, L"かな"}, {0x75, L"かな"}, {0x76, L"カナ"}, {0x77, L"ｶﾅ"}, {0x78, L"ｋａｎａ"}})
            {
                client.ResetDocument();
                Type(service, "kana");
                Settle(service);
                CHECK(Press(service, vk, vk == VK_RETURN ? L'\r' : L'\0'));
                Settle(service);
                std::printf("japanese key 0x%02x: %s\n", vk, U8(client.document).c_str());
                CHECK(client.document == text);
                CHECK(!service.IsComposing());
            }
            // 没有组合时 F 键还给应用；单独的标点直接出日语标点。
            CHECK(!Press(service, 0x76, L'\0'));
            client.ResetDocument();
            CHECK(Press(service, VK_OEM_COMMA, L','));
            Settle(service);
            CHECK(Press(service, VK_OEM_PERIOD, L'.'));
            Settle(service);
            CHECK(Press(service, VK_OEM_2, L'?', true));
            Settle(service);
            std::printf("japanese marks: %s\n", U8(client.document).c_str());
            CHECK(client.document == L"、。？");
            // 标点顶首选上屏。
            client.ResetDocument();
            Type(service, "kana");
            Settle(service);
            CHECK(Press(service, VK_OEM_PERIOD, L'.'));
            Settle(service);
            std::printf("japanese candidate + mark: %s\n", U8(client.document).c_str());
            CHECK(client.document.size() >= 2 && client.document.back() == L'。');
            CHECK(!service.IsComposing());
            // Home / End 移动读音里的光标。
            Type(service, "kana");
            Settle(service);
            CHECK(Press(service, VK_HOME, L'\0'));
            Settle(service);
            CHECK(client.markedCaret == 0);
            CHECK(Press(service, VK_END, L'\0'));
            Settle(service);
            CHECK(client.markedCaret == client.marked.size());
            cancel();
            // 单独的括号：候选关着时直接成对，光标在中间；再打右括号跨过去。
            client.ResetDocument();
            CHECK(Press(service, VK_OEM_4, L'['));
            Settle(service);
            std::printf("japanese bracket: %s|%s\n", U8(client.document).c_str(), U8(client.after).c_str());
            CHECK(client.document == L"「" && client.after == L"」");
            CHECK(Press(service, VK_OEM_6, L']'));
            Settle(service);
            CHECK(client.document == L"「」" && client.after.empty());
            // 括号候选。
            CHECK(!GetConfiguredJapaneseBracketCandidates());
            CHECK(SetConfiguredJapaneseBracketCandidates(true));
            reload();
            client.ResetDocument();
            CHECK(Press(service, VK_OEM_4, L'['));
            Settle(service);
            CHECK(service.IsComposing());
            CHECK(PumpUntil([] {
                const auto page = Global::LoadCandidatePageSnapshot();
                return !page->page_words.empty() && page->page_words.front() == L"「";
            }));
            CHECK(client.document.empty());
            CHECK(Press(service, '2', L'2'));
            Settle(service);
            std::printf("japanese bracket candidate: %s|%s\n", U8(client.document).c_str(), U8(client.after).c_str());
            CHECK(client.document.size() == 1 && client.document != L"「" && client.after.size() == 1);
            CHECK(!service.IsComposing());
            // 括号候选开着时接着打字母：括号成对上屏，字母在两半之间开始新的组合。
            client.ResetDocument();
            Press(service, VK_OEM_4, L'[');
            Settle(service);
            Type(service, "ka");
            Settle(service);
            std::printf("japanese bracket + letters: %s[%s]%s\n", U8(client.document).c_str(),
                        U8(client.marked).c_str(), U8(client.after).c_str());
            CHECK(client.document == L"「" && client.after == L"」" && client.marked == L"か");
            CHECK(Press(service, VK_SPACE, L' '));
            Settle(service);
            const std::wstring opened = client.document;
            CHECK(opened.size() >= 2 && client.after == L"」");
            // 右括号候选跨过刚才补出的那一半。
            Press(service, VK_OEM_6, L']');
            Settle(service);
            Press(service, VK_SPACE, L' ');
            Settle(service);
            CHECK(client.document == opened + L"」" && client.after.empty());
            // 宿主不支持当场移动光标时照原样写，不留下错位的另一半。
            client.movable = false;
            client.ResetDocument();
            Press(service, VK_OEM_4, L'[');
            Settle(service);
            Type(service, "ka");
            Settle(service);
            CHECK(client.document == L"「" && client.after.empty() && client.marked == L"か");
            cancel();
            CHECK(SetConfiguredJapaneseBracketCandidates(false));
            // 默认日语时按 R 临时输入全拼。
            Type(service, "");
            CHECK(Press(service, 'R', L'R', true));
            Type(service, "nihao");
            Settle(service);
            {
                // 按键处理完时，最后一个字母的候选页可能还没发布。
                CHECK(PumpUntil([] {
                    const auto shown = Global::LoadCandidatePageSnapshot();
                    return !shown->page_words.empty() && shown->page_words.front() == L"你好";
                }));
                const auto page = Global::LoadCandidatePageSnapshot();
                std::printf("reverse temporary: %s -> %s\n", U8(service.KeystrokeBuffer()).c_str(),
                            page->page_words.empty() ? "" : U8(page->page_words.front()).c_str());
            }
            cancel();

            // JIS 假名直输：按物理键位取假名（T 位置是「か」，I 位置是「に」，@ 位置是浊音符）。
            CHECK(SetConfiguredJapaneseSchema("jis_kana"));
            reload();
            CHECK(policyReaches(japanese::PreeditStyle::Kana, JisKana));
            CHECK(PressMac(service, 0x11, u't'));
            CHECK(PressMac(service, 0x22, u'i'));
            Settle(service);
            std::printf("JIS kana: %s / %s\n", U8(service.KeystrokeBuffer()).c_str(), U8(client.marked).c_str());
            CHECK(client.marked == L"かに");
            CHECK(PumpUntil([] { return GetPreeditWithCaretMarker() == L"かに\uE000"; }));
            CHECK(PressMac(service, 0x33, 0x7F));
            Settle(service);
            CHECK(client.marked == L"か");
            CHECK(PressMac(service, 0x21, u'['));
            Settle(service);
            CHECK(client.marked == L"が");
            CHECK(PressMac(service, 0x24, u'\r'));
            Settle(service);
            CHECK(!service.IsComposing());
            CHECK(!client.commits.empty() && client.commits.back() == L"が");
            // 没有扫描码的键（小键盘、合成的按键）不当假名键。
            WCHAR kana = 0;
            CHECK(ClassifyJisKana('A', 0x1E, 0, true, JisKana, L"", 0, kana) && kana == L'ち');
            CHECK(ClassifyJisKana('3', 0x04, 1, true, JisKana, L"", 0, kana) && kana == L'ぁ');
            CHECK(ClassifyJisKana(VK_OEM_102, 0x73, 0, true, JisKana, L"", 0, kana) && kana == L'ろ');
            CHECK(!ClassifyJisKana('A', 0, 0, true, JisKana, L"", 0, kana));
            CHECK(!ClassifyJisKana('A', 0x1E, 2, true, JisKana, L"", 0, kana));
            CHECK(!ClassifyJisKana(VK_NUMPAD1, 0x4F, 0, true, JisKana, L"", 0, kana));
            CHECK(!ClassifyJisKana('A', 0x1E, 0, true, Policy(0), L"", 0, kana));
            CHECK(SetConfiguredJapaneseSchema("romaji"));

            // Ctrl+Shift+R：开着时在中文与日语之间直接切换，不经过英文。
            CHECK(SetConfiguredInputMode("chinese"));
            CHECK(SetConfiguredJapaneseShortcutEnabled(true));
            reload();
            CHECK(PumpUntil([&] { return !service.IsJapaneseMode(); }));
            const auto pressCtrlShiftR = [&] {
                auto key = Key('R', 0x12, true);
                key.mods.ctrl = true;
                const bool eaten = service.HandleKey(key);
                key.kind = KeyInput::Kind::KeyUp;
                service.HandleKey(key);
                Settle(service);
                return eaten;
            };
            CHECK(pressCtrlShiftR());
            CHECK(PumpUntil([&] { return service.IsJapaneseMode() && GetActiveInputMode() == "japanese"; }));
            CHECK(service.IsImeOpen());
            CHECK(pressCtrlShiftR());
            CHECK(PumpUntil([&] { return !service.IsJapaneseMode() && GetActiveInputMode() == "chinese"; }));
            CHECK(SetConfiguredJapaneseShortcutEnabled(false));
            CHECK(!pressCtrlShiftR() || !service.IsJapaneseMode());
            CHECK(GetActiveInputMode() == "chinese");
            reload();

            // 这两项平时由候选窗的配置同步推送，无界面测试里自己推。
            const auto pushLanguageSettings = [&] {
                BroadcastLanguageSwitchState();
                BroadcastToTsfWorkerThreadViaNamedpipe(FanyImeWorkerReplyType::FullwidthFollowsLanguageChanged,
                                                       FormatFullwidthFollowsLanguageWorkerPayload());
                Pump(0.1);
            };
            // 切换目标设成中文 ↔ 日文后，单按 Shift 在两者之间切换，不经过英文。
            CHECK(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::ChineseJapanese));
            reload();
            pushLanguageSettings();
            TapShift(service);
            CHECK(PumpUntil([&] { return service.IsJapaneseMode() && service.IsImeOpen(); }));
            TapShift(service);
            CHECK(PumpUntil([&] { return !service.IsJapaneseMode() && service.IsImeOpen(); }));

            // 全半角跟随语言：中文切全角被记住，日语保持自己的半角，切回中文恢复全角。
            CHECK(SetConfiguredFullwidthFollowsLanguage(true));
            reload();
            pushLanguageSettings();
            CHECK(!service.IsFullWidth());
            service.ToggleDoubleSingleByteFromExternal();
            CHECK(service.IsFullWidth());
            CHECK(PumpUntil([] { return GetConfiguredChineseFullwidth(); }));
            CHECK(!GetConfiguredJapaneseFullwidth());
            TapShift(service);
            CHECK(PumpUntil([&] { return service.IsJapaneseMode(); }));
            CHECK(!service.IsFullWidth());
            TapShift(service);
            CHECK(PumpUntil([&] { return !service.IsJapaneseMode(); }));
            CHECK(service.IsFullWidth());
            CHECK(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::Follow));
            reload();
            pushLanguageSettings();
            TapShift(service);
            CHECK(!service.IsImeOpen() && !service.IsFullWidth()); // 英文总是半角
            TapShift(service);
            CHECK(service.IsImeOpen() && service.IsFullWidth());
            service.ToggleDoubleSingleByteFromExternal();
            CHECK(PumpUntil([] { return !GetConfiguredChineseFullwidth(); }));
            CHECK(SetConfiguredFullwidthFollowsLanguage(false));
            pushLanguageSettings();
            reload();

            // 成对标点：光标放回中间，右括号跳过去；移不动光标的宿主不补另一半。
            for (const bool movable : {true, false})
            {
                client.ResetDocument();
                client.movable = movable;
                Press(service, '9', L'(', true);
                Settle(service);
                CHECK(client.document == L"（" && client.after == (movable ? L"）" : L""));
                Type(service, "nihao");
                Settle(service);
                Press(service, VK_SPACE, L' ');
                Settle(service);
                Press(service, '0', L')', true);
                Settle(service);
                CHECK(client.document == L"（你好）" && client.after.empty());

                client.ResetDocument();
                Press(service, VK_OEM_7, L'"', true);
                Settle(service);
                Type(service, "nihao");
                Settle(service);
                Press(service, VK_SPACE, L' ');
                Settle(service);
                Press(service, VK_OEM_7, L'"', true);
                Settle(service);
                CHECK(client.document == L"“你好”" && client.after.empty());
            }
            client.movable = false;
            client.ResetDocument();

            // Chromium 把修饰键事件送两遍：重复的「按下」排在字符键或松开之后时，不能当成单按 Shift。
            client.ResetDocument();
            {
                const auto shiftEvent = [&](bool down) {
                    KeyInput key;
                    key.kind = down ? KeyInput::Kind::ModifierDown : KeyInput::Kind::ModifierUp;
                    key.vk = VK_SHIFT;
                    key.mods.shift = down;
                    service.HandleKey(key);
                };
                for (const bool afterRelease : {false, true})
                {
                    shiftEvent(true);
                    Press(service, '1', L'!', true);
                    if (afterRelease)
                        shiftEvent(false);
                    shiftEvent(true);
                    shiftEvent(false);
                    shiftEvent(false);
                    Settle(service);
                    CHECK(service.IsImeOpen());
                }
                CHECK(client.document == L"！！");
                Pump(0.05);
                TapShift(service);
                CHECK(!service.IsImeOpen());
                TapShift(service);
                CHECK(service.IsImeOpen());
            }

            // 标点锁定：锁成英文立刻生效，改回跟随也立刻恢复中文标点，不必先切一次中英文。
            for (const auto &[lock, payload, expected] :
                 {std::tuple{"english", L"2", L"!"}, std::tuple{"follow", L"0", L"！"}})
            {
                client.ResetDocument();
                CHECK(SetConfiguredPunctuationLock(lock));
                reload();
                BroadcastToTsfWorkerThreadViaNamedpipe(FanyImeWorkerReplyType::PunctuationLockChanged, payload);
                Pump(0.1);
                if (!Press(service, '1', L'!', true))
                    client.document += L"!"; // 英文标点交还宿主
                Settle(service);
                CHECK(client.document == expected);
            }
            client.ResetDocument();

            // V 模式：字母选词，数字是编码。
            CHECK(SetConfiguredVModeEnabled(true));
            reload();
            Pump(0.2); // worker 推送到前端
            Press(service, 'V', L'v');
            Type(service, "12");
            Settle(service);
            {
                const auto page = Global::LoadCandidatePageSnapshot();
                CHECK(page->page_words.size() >= 2);
                const std::wstring second = page->page_words.size() >= 2 ? page->page_words[1] : L"";
                CHECK(Press(service, 'B', L'b'));
                Settle(service);
                std::printf("V mode 'b' selects: %s\n", U8(second).c_str());
                CHECK(!client.commits.empty() && client.commits.back() == second);
                CHECK(!service.IsComposing());
            }

            // 回车上屏算式结果；算不出来时上屏原文，且不能卡住后面的输入。连打（回车时候选还没回来）也一样。
            for (const auto &[formula, expected] :
                 {std::pair{"1+2*3", L"7"}, std::pair{"1+", L"V1+"}, std::pair{"2^10", L"1024"}})
            {
                for (const bool wait : {true, false})
                {
                    client.ResetDocument();
                    Press(service, 'V', L'V');
                    for (const char *p = formula; *p != 0; ++p)
                    {
                        const UINT code = *p == '+' ? VK_OEM_PLUS : *p == '*' ? '8' : *p == '^' ? '6' : UINT(*p);
                        Press(service, code, static_cast<WCHAR>(*p));
                    }
                    if (wait)
                        Settle(service);
                    CHECK(Press(service, VK_RETURN, L'\r'));
                    Settle(service);
                    std::printf("V%s<enter> wait=%d: %s\n", formula, wait, U8(client.document).c_str());
                    CHECK(client.document == expected);
                    CHECK(!service.IsComposing());
                }
            }

            // 亲手造的词直接正式入库，不当成 30 天后会过期的自动新词。
            client.ResetDocument();
            Type(service, "nipiao");
            Settle(service);
            {
                const auto page = Global::LoadCandidatePageSnapshot();
                const auto found = std::find(page->page_words.begin(), page->page_words.end(), L"你");
                CHECK(found != page->page_words.end());
                if (found != page->page_words.end())
                {
                    const UINT digit = static_cast<UINT>('1' + (found - page->page_words.begin()));
                    Press(service, digit, static_cast<WCHAR>(digit));
                    Settle(service);
                    Press(service, VK_SPACE, L' ');
                    Settle(service);
                    const std::string word = U8(client.document);
                    const std::string user_db = user_dictionary::default_user_db_path();
                    CHECK(client.document.size() == 2);
                    CHECK(PumpUntil([&] {
                        return user_dictionary::is_user_inserted(user_db, user_dictionary::DictionaryKind::Pinyin,
                                                                 "ni'piao", word);
                    }));
                    const bool temporary = user_dictionary::confirm_temporary_pinyin_word(
                        metasequoia::data_file_path("msime.db").string(), user_db, "ni'piao", word);
                    std::printf("composed word: %s temporary=%d\n", word.c_str(), temporary);
                    CHECK(!temporary);
                }
            }

            // 繁体写法记忆：选过一次排在后面的写法，下次它排在这组最前；选回地区默认写法就忘掉。
            client.ResetDocument();
            const std::string before_character_set = GetConfiguredCharacterSet();
            CHECK(SetConfiguredCharacterSet("traditional"));
            reload();
            const auto first_fa = [&] {
                Type(service, "fa");
                Settle(service);
                const auto typed = std::chrono::steady_clock::now();
                // 繁体转换表第一次用时才加载，候选可能晚一点到，这时快照还停在只输入 f 的那一页。
                // 那一页也有「發」「髮」，但序号不同；等到没有 f 开头的其他读音才是 fa 的页。
                CHECK(PumpUntil([] {
                    const auto page = Global::LoadCandidatePageSnapshot();
                    return !page->page_words.empty() &&
                           std::none_of(page->page_words.begin(), page->page_words.end(), [](const std::wstring &word) {
                               return word == L"放" || word == L"分" || word == L"風" || word == L"方" || word == L"飛";
                           });
                }));
                std::printf("fa page wait: %lld ms\n",
                            static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                       std::chrono::steady_clock::now() - typed)
                                                       .count()));
                const auto page = Global::LoadCandidatePageSnapshot();
                const auto at = [&](const wchar_t *spelling) {
                    return std::find(page->page_words.begin(), page->page_words.end(), spelling) -
                           page->page_words.begin();
                };
                return std::make_tuple(at(L"發"), at(L"髮"), static_cast<std::ptrdiff_t>(page->page_words.size()));
            };
            const auto choose = [&](std::ptrdiff_t index) {
                const UINT digit = static_cast<UINT>('1' + index);
                Press(service, digit, static_cast<WCHAR>(digit));
                Settle(service);
            };
            const std::string journal = user_dictionary::default_user_db_path();
            {
                auto [fa, hair, count] = first_fa();
                std::printf("fa before: 發=%td 髮=%td\n", fa, hair);
                CHECK(fa < hair && hair < count);
                if (hair < count)
                {
                    choose(hair);
                    CHECK(!client.commits.empty() && client.commits.back() == L"髮");
                    CHECK(PumpUntil([&] {
                        return user_dictionary::traditional_variant_choice(journal, "fa", "发") == "髮";
                    }));
                    std::tie(fa, hair, count) = first_fa();
                    std::printf("fa after: 發=%td 髮=%td\n", fa, hair);
                    CHECK(hair < fa && fa < count);
                    if (fa < count)
                    {
                        choose(fa);
                        CHECK(PumpUntil([&] {
                            return !user_dictionary::traditional_variant_choice(journal, "fa", "发").has_value();
                        }));
                    }
                }
            }
            CHECK(SetConfiguredCharacterSet(before_character_set));
            reload();
            client.ResetDocument();
        }
        CHECK(SetConfiguredInputScheme("shuangpin"));
        CHECK(SetConfiguredShuangpinSchema("xiaohe"));
        CHECK(SetConfiguredShuangpinHelpcodeSchema("lantian"));
        CHECK(SetConfiguredShuangpinHelpcodeEnabled(true));
        CHECK(SetConfiguredShuangpinHelpcodeDirect(true));
        CHECK(SetConfiguredShowShuangpinHelpcodeInCandidateWindow(true));
        reload();
        Type(service, "ni");
        Settle(service);
        const auto sp = Global::LoadCandidatePageSnapshot();
        CHECK(!sp->page_views.empty() && sp->page_views.front().annotation == "(rX)");
        Press(service, VK_OEM_PLUS, L'=');
        Type(service, "rx");
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"ni|rx");
        Press(service, VK_SPACE, L' ');
        Settle(service);
        CHECK(!client.commits.empty() && client.commits.back() == L"你");
        CHECK(SetConfiguredShuangpinHelpcodeDirect(false));
        CHECK(SetConfiguredShuangpinHelpcodeTriggerSemicolon(true));
        CHECK(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
        CHECK(SetConfiguredShuangpinMidSentenceHelpcodeBacktick(true));
        reload();
        Type(service, "ni");
        CHECK(PressMac(service, 0x29, u';'));
        Type(service, "rx");
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"ni|rx");
        const auto guided = Global::LoadCandidatePageSnapshot();
        CHECK(!guided->page_views.empty() && guided->page_views.front().annotation == "(rX)");
        cancel();
        Type(service, "ni");
        CHECK(PressMac(service, 0x32, u'`'));
        Type(service, "rhc");
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"ni`rhc");
        CHECK(!Global::LoadCandidatePageSnapshot()->page_views.empty());
        Press(service, VK_SPACE, L' ');
        Settle(service);
        CHECK(!client.commits.empty() && client.commits.back() == L"你好");
        CHECK(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
        CHECK(!GetConfiguredShuangpinMidSentenceHelpcodeEnabled());
        CHECK(SetConfiguredShuangpinDirectHelpcodeEndTrigger(true));
        reload();
        Type(service, "nirx");
        CHECK(PressMac(service, 0x2C, u'/'));
        Type(service, "hc");
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"nirx/hc");
        CHECK(PressMac(service, 0x29, u';'));
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"nihc|");
        Press(service, VK_BACK, L'\b');
        Settle(service);
        CHECK(service.KeystrokeBuffer() == L"nirx/hc");
        cancel();
        CHECK(SetConfiguredInputScheme("wubi"));
        CHECK(SetConfiguredWubiMixedPinyin(true));
        CHECK(SetConfiguredWubiCodeHint(true));
        CHECK(GetConfiguredPagingHelpcodeActiveGroups() == 0);
        reload();
        Type(service, "zhong");
        Settle(service);
        CHECK(PumpUntil([] {
            const auto page = Global::LoadCandidatePageSnapshot();
            return std::any_of(page->page_views.begin(), page->page_views.end(), [](const auto &row) {
                return row.text == "中" && row.annotation == "(khk)";
            });
        }));
        cancel();
        service.Deactivate();
        Pump(0.05);
    }
    StopImeService();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    std::printf("document: %s\n", U8(client.document).c_str());
    std::fflush(stdout);
    return g_failures == 0 ? 0 : 1;
}
