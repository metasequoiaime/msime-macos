#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_settings_icons.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

// 设计稿：一个 hero 卡片、一个渠道列表卡片（GitHub / QQ / Telegram）和一条提示卡片。
namespace native_settings
{
namespace
{
enum class FeedbackBrand
{
    GitHub,
    QQ,
    Telegram,
};

// `.feedback-brand`: 42px tile, 1px neutral-faded border, 10px radius, colored brand mark.
class FeedbackBrandIcon : public msimeui::Visual
{
  public:
    explicit FeedbackBrandIcon(FeedbackBrand brand) : brand_(brand)
    {
    }

    SizeF Measure(const SizeF &) override
    {
        return {42.0f, 42.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 10.0f, Over(p.bgNeutralFaded, p.bgElevationBase));
        StrokeRounded(dr, bounds_, 10.0f, p.borderNeutralFaded, CssBorder());
        if (brand_ == FeedbackBrand::QQ)
        {
            static const std::string logo = LoadAssetSvg(L"qq-logo.svg");
            constexpr float kHeight = 27.0f;
            constexpr float kWidth = kHeight * 120.99969f / 143.88988f;
            const RectF box = {bounds_.x + (bounds_.width - kWidth) * 0.5f,
                               bounds_.y + (bounds_.height - kHeight) * 0.5f, kWidth, kHeight};
            DrawSvg(dr, logo, box);
            return;
        }
        constexpr float kIcon = 22.0f;
        const RectF box = {bounds_.x + (bounds_.width - kIcon) * 0.5f,
                           bounds_.y + (bounds_.height - kIcon) * 0.5f, kIcon, kIcon};
        if (brand_ == FeedbackBrand::GitHub)
            DrawIcon(dr, icons::kGithub, box, p.fgNeutral);
        else
            DrawIcon(dr, icons::kTelegram, box, Rgba(0x22, 0x9E, 0xD9));
    }

  private:
    FeedbackBrand brand_;
};

// Channel detail: caption-1 in the monospace font, single line with ellipsis.
class MonoLine : public msimeui::Visual
{
  public:
    MonoLine(std::wstring text, std::function<void()> onClick) : onClick_(std::move(onClick))
    {
        TextStyle style = MonoStyle(kFontCaption);
        style.lineHeight = kLineHeightCaption;
        layout_.Set(std::move(text), style);
    }
    SizeF Measure(const SizeF &availableSize) override
    {
        return {availableSize.width, 16.0f};
    }
    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }
    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        const bool hot = hovered_ && onClick_;
        CoreTextLayout *layout = layout_.Get(bounds_.width);
        if (!layout)
            return;
        const CORETEXT_TEXT_RANGE all = {0, static_cast<UINT32>(layout_.Text().size())};
        layout->SetUnderline(hot ? TRUE : FALSE, all);
        // text-overflow: ellipsis
        layout->SetMaxWidth(std::max(bounds_.width, 1.0f));
        if (!trimming_)
        {
            CORETEXT_TRIMMING trimming = {CORETEXT_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            CoreTextInlineObject *sign = nullptr;
            if (SUCCEEDED(DWriteFactory()->CreateEllipsisTrimmingSign(layout, &sign)))
            {
                layout->SetTrimming(&trimming, sign);
                sign->Release();
            }
            trimming_ = true;
        }
        QuartzRenderTarget *target = dr.GetRenderTarget();
        if (!target)
            return;
        target->PushAxisAlignedClip(ToD2D(bounds_), QUARTZ_ANTIALIAS_MODE_ALIASED);
        layout_.Draw(dr, {bounds_.x, bounds_.y}, hot ? p.fgNeutral : p.fgNeutralFaded, bounds_.width);
        target->PopAxisAlignedClip();
    }
    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = onClick_ && window_ && HitTest(window_->ClientPixelsToDips(point));
        return pressed_;
    }
    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (window_ && HitTest(window_->ClientPixelsToDips(point)) && onClick_)
        {
            // A handler may tear down the visual that owns onClick_ while it runs.
            const auto handler = onClick_;
            handler();
        }
        return true;
    }
    void OnMouseEnter() override
    {
        hovered_ = true;
        InvalidateVisual();
    }
    void OnMouseLeave() override
    {
        hovered_ = false;
        InvalidateVisual();
    }
    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, onClick_ ? IDC_HAND : IDC_ARROW);
    }

  private:
    TextLayout layout_;
    std::function<void()> onClick_;
    bool hovered_ = false;
    bool pressed_ = false;
    bool trimming_ = false;
};

CssButton::Style FeedbackActionStyle()
{
    // <Button variant="outline" size="small">
    CssButton::Style style;
    style.compact = true;
    return style;
}
} // namespace

VisualPtr BuildFeedbackPage(PageContext &context)
{
    PageBuilder page(L"反馈");
    page.SetTitleRole(TextRole::Secondary);
    SettingsModel *model = &context.model;
    const auto openUrl = [model](const std::string &url) { model->Post("openExternalUrl", Json(url)); };

    {
        auto hero = std::make_shared<PaddedSection>(
            MakeDocumentHero(L"反馈与交流", L"告诉我们你的想法",
                             L"遇到问题或有功能建议时，可以通过以下渠道提交和交流。"),
            Thickness{24.0f, 20.0f, 24.0f, 20.0f});
        hero->SetClipToRounded(true);
        page.AddRaw(hero, kPageGap);
    }

    struct Channel
    {
        FeedbackBrand brand;
        const wchar_t *title;
        const wchar_t *text;
        const wchar_t *detail;
        const char *url;
        const wchar_t *action;
        const char *copy;
    };
    const Channel channels[] = {
        {FeedbackBrand::GitHub, L"GitHub Issues", L"适合提交可复现的问题、功能建议和开发讨论。",
         L"github.com/metasequoiaime/MSIME-Windows/issues", "https://github.com/metasequoiaime/MSIME-Windows/issues",
         L"查看 Issues", nullptr},
        {FeedbackBrand::QQ, L"QQ 交流群", L"适合中文用户进行日常交流、测试反馈和使用讨论。", L"群号：829919142", nullptr,
         L"复制群号", "829919142"},
        {FeedbackBrand::Telegram, L"Telegram 群组", L"面向国际用户和开发者的即时讨论频道。", L"t.me/msimegroup",
         "https://t.me/msimegroup", L"打开群组", nullptr},
    };
    auto rows = std::make_shared<Column>(0.0f);
    for (size_t i = 0; i < std::size(channels); ++i)
    {
        const Channel &channel = channels[i];
        auto body = std::make_shared<Column>(2.0f);
        auto title = MakeLabel(channel.title, DocStyle(kFontBody, kWeightMedium, kLineHeightBody), TextRole::Primary);
        IndexSettingTitle(title, title->GetText(), channel.text);
        body->Add(title);
        body->Add(MakeLabel(channel.text, DocStyle(kFontBody, kWeightRegular, 1.6f, true), TextRole::Muted));
        std::function<void()> linkClick;
        if (channel.url)
        {
            const std::string url = channel.url;
            linkClick = [openUrl, url]() { openUrl(url); };
        }
        body->Add(std::make_shared<MonoLine>(channel.detail, linkClick));

        auto action = std::make_shared<CssButton>(channel.action, FeedbackActionStyle());
        if (channel.copy)
        {
            const std::string copy = channel.copy;
            const std::wstring label = channel.action;
            std::weak_ptr<CssButton> weak = action;
            HWND hwnd = context.host.Hwnd();
            auto timer = std::make_shared<std::unique_ptr<UiTimer>>();
            action->SetOnClick([model, copy, label, weak, hwnd, timer]() {
                model->Post("copyText", Json(copy));
                if (auto button = weak.lock())
                    button->SetText(L"已复制");
                *timer = std::make_unique<UiTimer>(hwnd, 1600, [weak, label, timer]() {
                    if (auto button = weak.lock())
                        button->SetText(label);
                    // One shot; the running tick is a copy, so the timer can go now.
                    timer->reset();
                });
            });
        }
        else
        {
            action->SetOnClick(linkClick);
        }

        auto row = std::make_shared<Row>(16.0f);
        row->SetAlign(Row::Align::Center);
        row->Add(std::make_shared<FeedbackBrandIcon>(channel.brand));
        row->Add(body, 1.0f);
        row->Add(action);
        rows->Add(std::make_shared<PaddedRow>(row, Thickness{20.0f, 14.0f, 20.0f, 14.0f}, 0.0f, i > 0));
    }
    auto channelsCard = std::make_shared<PaddedSection>(rows, Thickness{0.0f, 0.0f, 0.0f, 0.0f});
    channelsCard->SetClipToRounded(true);
    page.AddRaw(channelsCard, kPageGap);

    {
        auto body = std::make_shared<Column>(2.0f);
        body->Add(MakeLabel(L"提交问题时建议附上", DocStyle(kFontBody, kWeightMedium, kLineHeightBody), TextRole::Primary));
        body->Add(MakeLabel(L"系统版本、输入方案、复现步骤、相关截图，以及 Debug 输出中的关键日志。",
                            DocStyle(kFontBody, kWeightRegular, 1.6f, true), TextRole::Muted));
        auto row = std::make_shared<Row>(12.0f);
        row->SetAlign(Row::Align::Start);
        row->Add(std::make_shared<DocIconTile>(std::string(icons::kInfo), 32.0f, 16.0f, 8.0f,
                                               DocIconTile::Surface::Note));
        row->Add(body, 1.0f);
        auto note = std::make_shared<PaddedSection>(
            std::make_shared<PaddedRow>(row, Thickness{16.0f, 14.0f, 16.0f, 14.0f}, 0.0f, false),
            Thickness{0.0f, 0.0f, 0.0f, 0.0f});
        note->SetNeutralCard(true);
        note->SetClipToRounded(true);
        page.AddRaw(note, kPageGap);
    }
    return page.Build();
}
} // namespace native_settings
