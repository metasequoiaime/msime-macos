#include "zhuyin_input.h"

#include "key_input.h"
#include "text_client.h"
#include "config/ime_config.h"
#include "engine/providers/zhuyin_candidate_provider.h"
#include "engine/schemes/zhuyin_scheme.h"
#include "msimeui/Application.h"
#include "msimeui/Controls.h"
#include "msimeui/Scene.h"
#include "msimeui/Window.h"
#include "platform/mac/screen_coords.h"
#include "platform/mac/string_convert.h"

#include <algorithm>

using msime::text::Utf8ToWide;

struct ZhuyinInput::State
{
    ZhuyinCandidateProvider provider;
    ZhuyinScheme scheme{&provider};
    TextClient *client = nullptr;
    std::unique_ptr<msimeui::Window> window;
    std::shared_ptr<msimeui::CandidateList> list;
    size_t selected = 0;
    size_t pageSize = 9;

    ~State()
    {
        if (window)
            DestroyWindow(window->GetHandle());
    }

    bool CreateWindow()
    {
        if (window)
            return true;
        if (!msimeui::Application::Initialize())
            return false;
        auto panel = std::make_unique<msimeui::Window>(L"msimeui.Zhuyin", L"注音选词", 240, 32);
        panel->SetWindowStyle(WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST);
        panel->SetQuitOnDestroy(false);
        panel->SetRoundedCorners(true);
        panel->SetBackgroundColor(Quartz::ColorF(0x202124));
        if (!panel->Create())
            return false;
        list = std::make_shared<msimeui::CandidateList>();
        msimeui::CandidateList::Appearance style;
        style.fontFamily = L"PingFang TC";
        style.itemHeight = 30;
        style.itemGap = 0;
        style.contentPadLeft = 10;
        style.labelGap = 8;
        style.selectedBarInside = true;
        list->SetAppearance(style);
        list->SetOrientation(msimeui::CandidateList::Orientation::Vertical);
        list->SetOnItemActivated([this](size_t row) { Select(row); });
        auto scene = std::make_unique<msimeui::Scene>();
        scene->SetRoot(list);
        panel->SetScene(std::move(scene));
        window = std::move(panel);
        return true;
    }

    void Hide()
    {
        if (window)
            ShowWindow(window->GetHandle(), SW_HIDE);
        selected = 0;
    }

    void ShowPage()
    {
        const auto &items = scheme.candidates();
        if (!client || !scheme.list_open() || items.empty())
            return Hide();
        int point[2]{};
        if (!client->CaretAnchor(point))
        {
            double x = 0, y = 0;
            msime::mac::CursorPosition(x, y);
            point[0] = static_cast<int>(x);
            point[1] = static_cast<int>(y);
        }
        if (!CreateWindow())
            return;
        selected = std::min(selected, items.size() - 1);
        const auto first = selected / pageSize * pageSize;
        std::vector<msimeui::CandidateList::Item> rows;
        for (size_t i = first; i < std::min(first + pageSize, items.size()); ++i)
            rows.push_back({std::to_wstring(i - first + 1), Utf8ToWide(items[i].text), {}, {}, {}});
        const int height = static_cast<int>(rows.size()) * 30;
        const int width = 240;
        list->SetItems(std::move(rows));
        list->SetSelectedIndex(selected - first);
        const auto area = msime::mac::WorkAreaForPoint(point[0], point[1]);
        const int right = static_cast<int>(area.x + area.width);
        const int bottom = static_cast<int>(area.y + area.height);
        const int x = std::max(int(area.x), std::min(point[0], right - width));
        const int y = std::max(int(area.y), point[1] + height <= bottom ? point[1] : point[1] - height - 24);
        SetWindowPos(window->GetHandle(), HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(window->GetHandle(), nullptr, FALSE);
    }

    void Update()
    {
        auto committed = scheme.take_committed();
        const auto preedit = Utf8ToWide(scheme.reading());
        if (!committed.empty())
            client->InsertText(Utf8ToWide(committed));
        if (!preedit.empty())
            client->SetMarkedText(preedit, preedit.size());
        else if (committed.empty())
            client->ClearMarkedText();
        ShowPage();
    }

    void Select(size_t row)
    {
        if (client && scheme.list_open() && row < pageSize && scheme.select_candidate(selected / pageSize * pageSize + row))
            Update();
    }
};

ZhuyinInput::ZhuyinInput() = default;
ZhuyinInput::~ZhuyinInput() = default;

bool ZhuyinInput::Composing() const
{
    return state_ && state_->scheme.is_composing();
}

void ZhuyinInput::Finish(TextClient *client)
{
    if (!state_)
        return;
    const bool composing = Composing();
    const auto text = state_->scheme.take_text();
    state_->Hide();
    state_->client = nullptr;
    if (client && composing)
    {
        if (text.empty())
            client->ClearMarkedText();
        else
            client->InsertText(Utf8ToWide(text));
    }
}

bool ZhuyinInput::Handle(const KeyInput &input, TextClient &client)
{
    using namespace FanyImeZhuyin;
    if (!state_)
        state_ = std::make_unique<State>();
    auto &s = *state_;
    if (!s.provider.ready())
        return false;
    s.client = &client;
    const KeyContext context{true, Composing(), s.scheme.list_open(), input.mods.capsLock, CaptureIpcModifiers()};
    const auto action = ClassifyKey(input.vk, input.wch, context);
    switch (action)
    {
    case KeyAction::PassThrough:
        return false;
    case KeyAction::Hold:
        return true;
    case KeyAction::NavigateList: {
        const auto count = s.scheme.candidates().size();
        if (!count)
            return true;
        const bool back = input.vk == VK_UP || input.vk == VK_PRIOR || (input.vk == VK_TAB && input.mods.shift);
        if (input.vk == VK_PRIOR || input.vk == VK_NEXT || input.vk == VK_TAB)
        {
            // 与参考实现的 MoveCandidatePage 一致：整页翻，落在新页首项，首尾页不回绕。
            const size_t page = s.selected / s.pageSize;
            if (back ? page > 0 : (page + 1) * s.pageSize < count)
                s.selected = (back ? page - 1 : page + 1) * s.pageSize;
        }
        else if (back)
            s.selected = s.selected == 0 ? count - 1 : s.selected - 1;
        else
            s.selected = s.selected == count - 1 ? 0 : s.selected + 1;
        s.ShowPage();
        return true;
    }
    case KeyAction::SelectByNumber:
        s.Select(input.vk == VK_SPACE ? s.selected % s.pageSize : input.vk - (IsNumpadKey(input.vk) ? VK_NUMPAD1 : '1'));
        return true;
    default:
        s.scheme.handle_key(input.vk, context.modifiers_down, input.wch);
        if (!context.list_open && s.scheme.list_open())
            s.pageSize = static_cast<size_t>(std::clamp(GetConfiguredCandidatePageSize(), 1, 9));
        s.Update();
        return true;
    }
}
