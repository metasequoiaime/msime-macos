#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_settings_icons.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

#include <cmath>

namespace native_settings
{
namespace
{
constexpr float kDocResourceMinWidth = 220.0f;
constexpr float kDocResourceGap = 10.0f;

// `.doc-resource`: bordered tile inside `.doc-resource-grid`; hover lightens fill and border.
class DocResourceCard : public msimeui::Panel
{
  public:
    DocResourceCard(std::string icon, std::wstring title, std::wstring description, std::function<void()> onClick)
        : onClick_(std::move(onClick))
    {
        tile_ = std::make_shared<DocIconTile>(std::move(icon), 32.0f, 16.0f, 8.0f,
                                              DocIconTile::Surface::Resource);
        title_ = MakeLabel(std::move(title), DocStyle(kFontBody, kWeightMedium, kLineHeightBody), TextRole::Primary);
        IndexSettingTitle(title_, title_->GetText(), description);
        description_ = MakeLabel(std::move(description), DocStyle(kFontCaption, kWeightRegular, kLineHeightCaption),
                                 TextRole::Muted);
        AddChild(tile_);
        AddChild(title_);
        AddChild(description_);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const float border = CssBorder();
        const float innerWidth = std::max(availableSize.width - border * 2.0f - 24.0f, 0.0f);
        bodyWidth_ = std::max(innerWidth - 32.0f - 12.0f - 16.0f - 12.0f, 0.0f);
        tile_->MeasureInLayout({32.0f, availableSize.height});
        titleSize_ = title_->MeasureInLayout({bodyWidth_, availableSize.height});
        descriptionSize_ = description_->MeasureInLayout({bodyWidth_, availableSize.height});
        bodyHeight_ = titleSize_.height + 1.0f + descriptionSize_.height;
        contentHeight_ = std::max(32.0f, bodyHeight_);
        return {availableSize.width, contentHeight_ + 22.0f + border * 2.0f};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float border = CssBorder();
        const float innerX = finalRect.x + border + 12.0f;
        const float innerY = finalRect.y + border + 11.0f;
        const float innerWidth = std::max(finalRect.width - border * 2.0f - 24.0f, 0.0f);
        tile_->ArrangeInLayout({innerX, innerY + (contentHeight_ - 32.0f) * 0.5f, 32.0f, 32.0f});
        const float bodyX = innerX + 32.0f + 12.0f;
        const float bodyY = innerY + (contentHeight_ - bodyHeight_) * 0.5f;
        title_->ArrangeInLayout({bodyX, bodyY, bodyWidth_, titleSize_.height});
        description_->ArrangeInLayout({bodyX, bodyY + titleSize_.height + 1.0f, bodyWidth_, descriptionSize_.height});
        arrowRect_ = {innerX + innerWidth - 16.0f, innerY + (contentHeight_ - 16.0f) * 0.5f, 16.0f, 16.0f};
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 8.0f, hovered_ ? p.bgNeutral : Over(p.bgNeutralFaded, p.bgElevationBase));
        StrokeRounded(dr, bounds_, 8.0f, hovered_ ? p.borderNeutral : p.borderNeutralFaded, CssBorder());
        tile_->Render(dr);
        title_->Render(dr);
        description_->Render(dr);
        DrawIcon(dr, icons::kArrowUpRight, arrowRect_, hovered_ ? p.fgNeutral : p.fgNeutralFaded);
    }

    msimeui::Visual *FindVisualAt(const PointF &point) override
    {
        return HitTest(point) ? this : nullptr;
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
            const auto handler = onClick_;
            handler();
        }
        return true;
    }

    void OnMouseEnter() override
    {
        hovered_ = true;
        if (tile_)
            tile_->SetSurface(DocIconTile::Surface::ResourceHover);
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        pressed_ = false;
        if (tile_)
            tile_->SetSurface(DocIconTile::Surface::Resource);
        InvalidateVisual();
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, onClick_ ? IDC_HAND : IDC_ARROW);
    }

  private:
    std::shared_ptr<DocIconTile> tile_;
    std::shared_ptr<Label> title_;
    std::shared_ptr<Label> description_;
    std::function<void()> onClick_;
    float bodyWidth_ = 0.0f;
    float bodyHeight_ = 0.0f;
    float contentHeight_ = 0.0f;
    SizeF titleSize_ = {};
    SizeF descriptionSize_ = {};
    RectF arrowRect_ = {};
    bool hovered_ = false;
    bool pressed_ = false;
};

// `.doc-resource-grid`: repeat(auto-fit, minmax(220px, 1fr)); gap 10px.
class DocResourceGrid : public msimeui::Panel
{
  public:
    DocResourceGrid() = default;

    SizeF Measure(const SizeF &availableSize) override
    {
        const size_t count = children_.size();
        if (count == 0)
            return {};
        const float width = std::max(availableSize.width, 0.0f);
        int columns = static_cast<int>(std::floor((width + kDocResourceGap) / (kDocResourceMinWidth + kDocResourceGap)));
        columns = std::max(1, std::min(columns, static_cast<int>(count)));
        const float cellWidth = std::max((width - kDocResourceGap * static_cast<float>(columns - 1)) /
                                             static_cast<float>(columns),
                                         0.0f);
        const size_t rows = (count + static_cast<size_t>(columns) - 1) / static_cast<size_t>(columns);
        rowHeights_.assign(rows, 0.0f);
        sizes_.assign(count, SizeF{});
        for (size_t i = 0; i < count; ++i)
        {
            sizes_[i] = children_[i]->MeasureInLayout({cellWidth, availableSize.height});
            rowHeights_[i / static_cast<size_t>(columns)] =
                std::max(rowHeights_[i / static_cast<size_t>(columns)], sizes_[i].height);
        }
        float height = 0.0f;
        for (size_t r = 0; r < rows; ++r)
            height += rowHeights_[r] + (r > 0 ? kDocResourceGap : 0.0f);
        cellWidth_ = cellWidth;
        columns_ = columns;
        return {width, height};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        if (children_.empty())
            return;
        const float cellWidth = cellWidth_;
        const size_t rows = rowHeights_.size();
        const size_t count = children_.size();
        size_t index = 0;
        float y = finalRect.y;
        for (size_t r = 0; r < rows; ++r)
        {
            const float rowHeight = rowHeights_[r];
            for (int c = 0; c < columns_ && index < count; ++c, ++index)
            {
                children_[index]->ArrangeInLayout(
                    {finalRect.x + (cellWidth + kDocResourceGap) * static_cast<float>(c), y, cellWidth, rowHeight});
            }
            y += rowHeight + kDocResourceGap;
        }
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        for (const auto &child : children_)
            child->Render(dr);
    }

  private:
    std::vector<SizeF> sizes_;
    std::vector<float> rowHeights_;
    float cellWidth_ = 0.0f;
    int columns_ = 1;
};

// `.help-feature`: 32px icon tile, then a title and a wrapping description, 11px vertical padding.
class HelpFeatureRow : public msimeui::Panel
{
  public:
    HelpFeatureRow(std::string icon, std::wstring title, std::vector<RichParagraph::Run> runs, bool topBorder)
        : topBorder_(topBorder)
    {
        tile_ = std::make_shared<DocIconTile>(std::move(icon));
        title_ = MakeLabel(std::move(title), DocStyle(kFontBody, kWeightMedium, kLineHeightBody), TextRole::Primary);
        IndexSettingTitle(title_, title_->GetText());
        TextStyle descriptionStyle = DocStyle(kFontBody, kWeightRegular, 1.7f, true);
        descriptionStyle.letterSpacing = -0.02f;
        description_ = std::make_shared<RichParagraph>(std::move(runs), descriptionStyle,
                                                       []() { return CurrentPalette().fgNeutralFaded; },
                                                       [](const std::string &) {});
        AddChild(tile_);
        AddChild(title_);
        AddChild(description_);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const float border = topBorder_ ? CssBorder() : 0.0f;
        bodyWidth_ = std::max(availableSize.width - 32.0f - 12.0f, 0.0f);
        tile_->MeasureInLayout({32.0f, availableSize.height});
        titleSize_ = title_->MeasureInLayout({bodyWidth_, availableSize.height});
        descriptionSize_ = description_->MeasureInLayout({bodyWidth_, availableSize.height});
        bodyHeight_ = titleSize_.height + 2.0f + descriptionSize_.height;
        contentHeight_ = std::max(32.0f, bodyHeight_);
        return {availableSize.width, contentHeight_ + 22.0f + border};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float border = topBorder_ ? CssBorder() : 0.0f;
        const float top = finalRect.y + border + 11.0f;
        tile_->ArrangeInLayout({finalRect.x, top, 32.0f, 32.0f});
        const float bodyX = finalRect.x + 32.0f + 12.0f;
        title_->ArrangeInLayout({bodyX, top, bodyWidth_, titleSize_.height});
        description_->ArrangeInLayout({bodyX, top + titleSize_.height + 2.0f, bodyWidth_, descriptionSize_.height});
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (topBorder_)
            FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, CurrentPalette().borderDivider);
        tile_->Render(dr);
        title_->Render(dr);
        description_->Render(dr);
    }

  private:
    std::shared_ptr<DocIconTile> tile_;
    std::shared_ptr<Label> title_;
    std::shared_ptr<RichParagraph> description_;
    bool topBorder_ = false;
    float bodyWidth_ = 0.0f;
    float bodyHeight_ = 0.0f;
    float contentHeight_ = 0.0f;
    SizeF titleSize_ = {};
    SizeF descriptionSize_ = {};
};

// The centered caption under the help cards: `padding: 4px 0 8px`, caption-1 centered.
class HelpFooter : public msimeui::Visual
{
  public:
    explicit HelpFooter(std::wstring text)
    {
        TextStyle style = DocStyle(kFontCaption, kWeightRegular, kLineHeightCaption, true);
        style.align = CORETEXT_TEXT_ALIGNMENT_CENTER;
        label_ = MakeLabel(std::move(text), style, TextRole::Muted);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        labelSize_ = label_->MeasureInLayout({availableSize.width, availableSize.height});
        return {availableSize.width, labelSize_.height + 4.0f + 8.0f};
    }
    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        label_->ArrangeInLayout({finalRect.x, finalRect.y + 4.0f, finalRect.width, labelSize_.height});
    }
    void Render(msimeui::DeviceResources &dr) override
    {
        label_->Render(dr);
    }

  private:
    std::shared_ptr<Label> label_;
    SizeF labelSize_ = {};
};
} // namespace

VisualPtr BuildHelpPage(PageContext &context)
{
    PageBuilder page(L"帮助");
    page.SetTitleRole(TextRole::Secondary);
    SettingsModel *model = &context.model;
    const auto openUrl = [model](const std::string &url) { model->Post("openExternalUrl", Json(url)); };

    {
        auto hero = std::make_shared<Column>(16.0f);
        auto body = std::make_shared<Column>(4.0f);
        TextStyle eyebrowStyle = DocStyle(kFontCaption, kWeightBold, kLineHeightCaption);
        eyebrowStyle.letterSpacing = eyebrowStyle.size * 0.08f;
        body->Add(MakeLabel(L"帮助与文档", eyebrowStyle, TextRole::Muted));
        auto title = MakeLabel(L"水杉输入法", DocStyle(20.0f, kWeightBold, 24.0f / 20.0f), TextRole::Primary);
        IndexSettingTitle(title, title->GetText());
        body->Add(title);
        TextStyle heroTextStyle = DocStyle(kFontBody, kWeightRegular, 1.7f, true);
        // CoreText 量出的这行比浏览器宽不到 1px，默认宽度下会在「版本。」前折行；收紧一点字距保持单行。
        heroTextStyle.letterSpacing = -0.03f;
        body->Add(MakeLabel(L"水杉（msime-macos）是一款适用于 Apple Silicon 的中文输入法，支持 macOS 13 及以上版本。",
                            heroTextStyle, TextRole::Muted));
        hero->Add(body);

        auto grid = std::make_shared<DocResourceGrid>();
        struct Resource
        {
            const wchar_t *title;
            const wchar_t *description;
            std::string_view icon;
            const char *url;
        };
        const Resource resources[] = {
            {L"使用文档 Wiki", L"安装、配置与功能说明", icons::kBookText,
             "https://github.com/metasequoiaime/msime-windows/wiki"},
            {L"常见问题（FAQ）", L"常见故障与使用疑问", icons::kCircleHelp,
             "https://github.com/metasequoiaime/msime-windows/wiki/FAQ"},
        };
        for (const Resource &resource : resources)
        {
            const std::string url = resource.url;
            grid->AddChild(std::make_shared<DocResourceCard>(
                std::string(resource.icon), resource.title, resource.description,
                [openUrl, url]() { openUrl(url); }));
        }
        hero->Add(grid);
        auto card = std::make_shared<PaddedSection>(hero, Thickness{24.0f, 20.0f, 24.0f, 20.0f});
        card->SetClipToRounded(true);
        page.AddRaw(card, kPageGap);
    }

    {
        auto section = std::make_shared<Column>(8.0f);
        section->Add(MakeTitle(L"快速上手"));
        section->Add(MakeLabel(L"安装输入法后，按一下 fn（地球键）即可切换输入源，也可以在菜单栏的输入法菜单里选择「水杉」，"
                               L"或使用系统设置的输入法切换快捷键。默认是全拼输入法。",
                               DocStyle(kFontBody, kWeightRegular, 1.8f, true), TextRole::Muted));
        auto card = std::make_shared<PaddedSection>(section, Thickness{24.0f, 20.0f, 24.0f, 20.0f});
        card->SetClipToRounded(true);
        page.AddRaw(card, kPageGap);
    }

    {
        auto section = std::make_shared<Column>(8.0f);
        section->Add(MakeTitle(L"基本功能"));
        auto list = std::make_shared<Column>(0.0f);
        list->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        const std::wstring helpcodesPrefix =
            L"支持自然码、蓝天小雨点、首右 2.0、首右 plus、小鹤和拼音加加，也可以把自己的辅助码文件放进数据目录下的 ";
        const std::wstring helpcodesSuffix =
            L" 文件夹导入。可在「辅助码」页进行开关和切换；打字时，全拼用大写字母唤起单码和双码辅助，双拼默认单码辅助，"
            L"第二个码是大写字母时使用完整双码筛选。";
        list->Add(std::make_shared<HelpFeatureRow>(
            std::string(icons::kKeyboard), L"输入方案",
            std::vector<RichParagraph::Run>{
                {L"支持全拼、双拼和五笔，可在设置窗口的「输入」页切换方案；全拼和双拼均支持辅助码。", {}, false}},
            false));
        list->Add(std::make_shared<HelpFeatureRow>(
            std::string(icons::kHash), L"辅助码",
            std::vector<RichParagraph::Run>{{helpcodesPrefix, {}, false},
                                            {L"helpcodes/custom", {}, true},
                                            {helpcodesSuffix, {}, false}},
            true));
        list->Add(std::make_shared<HelpFeatureRow>(
            std::string(icons::kSparkles), L"整句与云候选",
            std::vector<RichParagraph::Run>{
                {L"在「整句与云候选」页设置整句模型、云候选和 AI 联想；需要使用网络代理时，请前往「高级」页设置。",
                 {},
                 false}},
            true));
        list->Add(std::make_shared<HelpFeatureRow>(
            std::string(icons::kLanguages), L"翻译与英文候选",
            std::vector<RichParagraph::Run>{
                {L"在「翻译与英文候选」页设置候选词翻译，以及英文上屏后是否自动补空格。", {}, false}},
            true));
        section->Add(list);
        auto card = std::make_shared<PaddedSection>(section, Thickness{24.0f, 20.0f, 24.0f, 20.0f});
        card->SetClipToRounded(true);
        page.AddRaw(card, kPageGap);
    }

    page.AddRaw(std::make_shared<HelpFooter>(
                    L"没有找到答案？可以前往「反馈」页通过 GitHub、QQ 或 Telegram 联系我们。"),
                0.0f);
    return page.Build();
}
} // namespace native_settings
