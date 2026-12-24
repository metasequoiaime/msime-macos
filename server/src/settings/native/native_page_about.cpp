#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_settings_icons.h"

#include "msime_version.h"
#include "settings/native/native_settings_update_download.h"
#include "settings/update_channel.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

#include "settings/mac/settings_dialogs_mac.h"
#include "utils/http_client.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <regex>

using msimeui::apple::AppleRef;

// partials/about-settings.html + modules/about-settings.ts + modules/update-manifest.ts;
// styles in styles/modules/document-settings.css (.about-*).
namespace native_settings
{
namespace
{
constexpr char kUpdateManifestUrl[] = "https://msime.app/update.json";
constexpr char kReleasesPageUrl[] = "https://github.com/metasequoiaime/msime-macos/releases";
constexpr char kDownloadMirrorPrefix[] = "https://dl.msime.app/gh/";
// macOS：清单里的 installerName / installerSha256 是 Windows 安装包；macOS 包读 macosInstallerName /
// macosInstallerSha256（MetasequoiaIME_macOS_v<版本>.pkg），与 update_check.cpp 一致。
constexpr char kInstallerNameField[] = "macosInstallerName";
constexpr char kInstallerSha256Field[] = "macosInstallerSha256";
// 打包脚本目前只产出 zip，没有自动下载要的 .pkg。发布 .pkg 并写进清单之后改成 true，自动下载的开关才显示。
constexpr bool kMacInstallerPublished = false;
constexpr char kWebsiteUrl[] = "https://msime.app/";
constexpr char kLicenseUrl[] = "https://github.com/metasequoiaime/msime-macos/blob/main/LICENSE";
constexpr char kPrivacyUrl[] = "https://github.com/metasequoiaime/msime-macos/blob/main/PRIVACY.md";
// The version the page shows (partials/about-settings.html), sourced from version.txt.
constexpr char kShownVersion[] = "v" MSIME_PRODUCT_VERSION;

struct Version
{
    std::string display;
    std::vector<long> parts;
};

// 官网清单由各平台共用，version 是最近一次发布的版本。没有登记 macOS 安装包时，那一版只有 Windows 包，
// 不能当成 macOS 的新版本提示，更不能把人带去 Windows 的发布页。
bool ManifestHasMacInstaller(const nlohmann::json &manifest)
{
    const auto field = [&manifest](const char *key) {
        const auto found = manifest.find(key);
        return found != manifest.end() && found->is_string() ? found->get<std::string>() : std::string();
    };
    return update_download::IsInstallerName(field(kInstallerNameField)) &&
           update_download::IsSha256Hex(field(kInstallerSha256Field));
}

// macOS 包可能挂在本仓或共用的 Release 上，只要求是组织下的发布页。
bool IsTrustedReleaseUrl(const std::string &url)
{
    return url == kReleasesPageUrl || !update_channel::TagFromReleaseUrl(url).empty();
}

bool ParseVersion(const std::string &value, Version &version)
{
    static const std::regex pattern(R"(^\s*[vV]?(\d+(?:\.\d+)*)(?:[-+].*)?\s*$)");
    std::smatch match;
    if (!std::regex_match(value, match, pattern))
        return false;
    version.display = match[1].str();
    version.parts.clear();
    size_t start = 0;
    while (start <= version.display.size())
    {
        const size_t dot = version.display.find('.', start);
        version.parts.push_back(std::stol(version.display.substr(start, dot - start)));
        if (dot == std::string::npos)
            break;
        start = dot + 1;
    }
    return true;
}

int CompareVersions(const Version &left, const Version &right)
{
    const size_t length = std::max(left.parts.size(), right.parts.size());
    for (size_t i = 0; i < length; ++i)
    {
        const long l = i < left.parts.size() ? left.parts[i] : 0;
        const long r = i < right.parts.size() ? right.parts[i] : 0;
        if (l != r)
            return l < r ? -1 : 1;
    }
    return 0;
}

// GET; empty on any failure. Runs on a worker thread.
// macOS：WinHTTP → utils/http_client.h（libcurl，按 [network] 配置走代理）。
std::string HttpGet(const std::string &url)
{
    HttpClient::Request request;
    request.url = url;
    request.user_agent = "MetasequoiaImeSettings";
    request.connect_timeout_ms = 10000;
    request.receive_timeout_ms = 10000;
    request.max_body_bytes = 1024 * 1024;
    const HttpClient::Response response = HttpClient::Perform(request);
    return response.ok() ? response.body : std::string();
}

// `.doc-mark`: 52px tile with a 42px logo.
class AboutMark : public msimeui::Visual
{
  public:
    SizeF Measure(const SizeF &) override
    {
        return {52.0f, 52.0f};
    }
    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }
    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 12.0f, Over(p.bgNeutralFaded, p.bgElevationBase));
        StrokeRounded(dr, bounds_, 12.0f, p.borderNeutralFaded, 1.0f);
        DrawSvg(dr, std::string(icons::kLogo), {bounds_.x + 5.0f, bounds_.y + 5.0f, 42.0f, 42.0f});
    }
};

// `.doc-chip`: 22px tall, 8px side padding, 6px radius, caption-1 neutral-faded.
class DocChip : public msimeui::Visual
{
  public:
    explicit DocChip(std::wstring text) : text_(std::move(text)), style_(DocStyle(kFontCaption))
    {
        width_ = std::ceil(MeasureTextWidth(text_, style_)) + 16.0f;
    }
    SizeF Measure(const SizeF &) override
    {
        return {width_, 22.0f};
    }
    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }
    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 6.0f, Over(p.bgNeutralFaded, p.bgElevationBase));
        DrawTextInRect(dr, text_, style_, {bounds_.x + 8.0f, bounds_.y, bounds_.width - 16.0f, bounds_.height},
                       p.fgNeutralFaded, true);
    }

  private:
    std::wstring text_;
    TextStyle style_;
    float width_ = 0.0f;
};

// `.doc-link-row`: icon tile, title (+ detail), external-link arrow; hover fill, whole row clickable.
class DocLinkRow : public msimeui::Panel
{
  public:
    DocLinkRow(std::string icon, std::wstring title, std::wstring detail, bool topBorder, std::function<void()> onClick)
        : topBorder_(topBorder), onClick_(std::move(onClick)), detailText_(std::move(detail))
    {
        tile_ = std::make_shared<DocIconTile>(std::move(icon));
        title_ = MakeLabel(std::move(title), DocStyle(13.0f, CORETEXT_FONT_WEIGHT_MEDIUM), TextRole::Primary);
        IndexSettingTitle(title_, title_->GetText(), detailText_);
        AddChild(tile_);
        AddChild(title_);
        if (!detailText_.empty())
        {
            detail_ = MakeLabel(detailText_, DocStyle(kFontCaption), TextRole::Muted);
            AddChild(detail_);
        }
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        const float innerWidth = std::max(availableSize.width - 20.0f * 2.0f, 0.0f);
        bodyWidth_ = std::max(innerWidth - 32.0f - 16.0f - 14.0f * 2.0f, 0.0f);
        tile_->MeasureInLayout({32.0f, availableSize.height});
        titleSize_ = title_->MeasureInLayout({bodyWidth_, availableSize.height});
        detailSize_ = detail_ ? detail_->MeasureInLayout({bodyWidth_, availableSize.height}) : SizeF{};
        bodyHeight_ = titleSize_.height + (detail_ ? 2.0f + detailSize_.height : 0.0f);
        contentHeight_ = std::max(32.0f, bodyHeight_);
        const float border = topBorder_ ? CssBorder() : 0.0f;
        return {availableSize.width, std::max(54.0f, contentHeight_ + 22.0f) + border};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float border = topBorder_ ? CssBorder() : 0.0f;
        const float innerWidth = std::max(finalRect.width - 40.0f, 0.0f);
        const float innerHeight = std::max(finalRect.height - border - 22.0f, 0.0f);
        const float contentY = finalRect.y + border + 11.0f + std::max((innerHeight - contentHeight_) * 0.5f, 0.0f);
        const float contentX = finalRect.x + 20.0f;
        const float bodyY = contentY + std::max((contentHeight_ - bodyHeight_) * 0.5f, 0.0f);
        tile_->ArrangeInLayout({contentX, contentY + (contentHeight_ - 32.0f) * 0.5f, 32.0f, 32.0f});
        title_->ArrangeInLayout({contentX + 32.0f + 14.0f, bodyY, bodyWidth_, titleSize_.height});
        if (detail_)
            detail_->ArrangeInLayout(
                {contentX + 32.0f + 14.0f, bodyY + titleSize_.height + 2.0f, bodyWidth_, detailSize_.height});
        arrowRect_ = {contentX + innerWidth - 16.0f, contentY + (contentHeight_ - 16.0f) * 0.5f, 16.0f, 16.0f};
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        if (hovered_)
            FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, bounds_.height},
                     Over(p.bgNeutralFaded, p.bgElevationBase));
        if (topBorder_)
            FillRect(dr, {bounds_.x, bounds_.y, bounds_.width, CssBorder()}, p.borderDivider);
        tile_->Render(dr);
        title_->Render(dr);
        if (detail_)
            detail_->Render(dr);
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
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        pressed_ = false;
        InvalidateVisual();
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, onClick_ ? IDC_HAND : IDC_ARROW);
    }

  private:
    std::shared_ptr<DocIconTile> tile_;
    std::shared_ptr<Label> title_;
    std::shared_ptr<Label> detail_;
    std::wstring detailText_;
    bool topBorder_ = false;
    std::function<void()> onClick_;
    float bodyWidth_ = 0.0f;
    float bodyHeight_ = 0.0f;
    float contentHeight_ = 0.0f;
    SizeF titleSize_ = {};
    SizeF detailSize_ = {};
    RectF arrowRect_ = {};
    bool hovered_ = false;
    bool pressed_ = false;
};

CssButton::Style DialogButtonStyle(bool primary)
{
    // .about-dialog-button: min-width 76px, padding 7px 13px, radius 6px, 12px.
    CssButton::Style style;
    style.look = primary ? CssButton::Look::Accent : CssButton::Look::Secondary;
    style.minWidth = 76.0f;
    style.paddingX = 13.0f;
    style.paddingY = 7.0f;
    style.fontSize = 12.0f;
    return style;
}

struct AboutState
{
    std::shared_ptr<CssButton> check;
    // 后台已下载好安装包时出现在「自动下载更新」一行的「立即安装」。只有正式版才有。
    std::shared_ptr<CssButton> install;
    // 每秒读一次后台进度。放在这里是为了让它跟页面同生共死：页面根节点（OwnerBox）持有
    // AboutState，页面销毁时定时器随之析构并 KillTimer。
    std::unique_ptr<UiTimer> progressTimer;
    std::shared_ptr<Label> status;
    std::shared_ptr<Hideable> statusBox;
};

// 收尾：恢复按钮，把结论写给用户看。下载版复用它。
inline void FinishUpdateDownload(const std::shared_ptr<AboutState> &state, const bool ok, const std::wstring &message)
{
    state->check->SetDisabled(false);
    state->check->SetText(L"检查更新");
    if (state->install)
        state->install->SetDisabled(false);
    state->status->SetText(message);
    state->status->SetRole(ok ? TextRole::Accent : TextRole::Danger);
    state->statusBox->SetVisible(true);
}

// 当前构建的版本号，按 update_channel 的规则解析。和 Server 判断「比本机新」用的是同一套。
bool CurrentChannelVersion(update_channel::Version &current)
{
    return update_channel::Parse(MSIME_PRODUCT_VERSION, current) && current.valid;
}

// 进度文件里的版本是否真比本机新。装完新版本后 Server 要等下一轮轮询才会把进度收回
// Idle，这段时间里不能再显示「等待安装」。
bool IsNewerThanCurrent(const std::string &version)
{
    update_channel::Version current;
    update_channel::Version recorded;
    return CurrentChannelVersion(current) && update_channel::Parse(version, recorded) && recorded.valid &&
           recorded.kind == current.kind && update_channel::Compare(recorded, current) > 0;
}

// 下载结束后恢复按钮并给出结果。成功时先用清单摘要重新核对一遍磁盘上的文件，
// 再交给系统打开：它已经校验过，接下来是 UAC 和 Inno Setup 自己的界面，每一步仍由
// 用户确认。重核对是为了堵住「校验完成」到「用户点 UAC」之间被替换的窗口。
void FinishUpdateDownload(const std::shared_ptr<AboutState> &state, const std::string &installer_path,
                          const std::string &expected_digest, const std::string &message)
{
    if (installer_path.empty())
    {
        FinishUpdateDownload(state, false, Widen(message.empty() ? "下载失败" : message));
        return;
    }
    const std::filesystem::path path = std::filesystem::u8path(installer_path);
    if (!update_download::FileMatchesDigest(path, expected_digest))
    {
        FinishUpdateDownload(state, false, L"安装包在打开前核对失败，请重试");
        return;
    }
    // macOS：.pkg 交给「安装器」打开（参考实现是 ShellExecuteW 拉起 Setup.exe）。
    if (!settings_mac::OpenPath(path))
        FinishUpdateDownload(state, false, L"安装包已下载，但无法自动打开，请重试");
    else
        FinishUpdateDownload(state, true, L"安装包已下载并通过校验，已打开安装程序");
}

void ShowUpdateDialog(PageContext &context, const Version &latest, const std::string &releaseUrl,
                      const std::string &mirrorUrl, const nlohmann::json &manifest)
{
    SettingsModel *model = &context.model;
    HostServices *host = &context.host;
    auto column = std::make_shared<Column>(0.0f);
    column->Add(MakeLabel(L"发现新版本", DocStyle(16.0f, CORETEXT_FONT_WEIGHT_SEMI_BOLD), TextRole::Primary));
    auto message = MakeLabel(L"水杉 v" + Widen(latest.display) + L" 已发布，是否前往下载？",
                             DocStyle(13.0f, CORETEXT_FONT_WEIGHT_NORMAL, 1.65f, true), TextRole::Muted);
    message->SetMargin({0.0f, 10.0f, 0.0f, 0.0f});
    column->Add(message);

    // describeInstallerTrust
    static const std::regex installerName(R"(^MetasequoiaIME_macOS_v[\w.-]+\.pkg$)", std::regex::icase);
    static const std::regex sha256(R"(^[0-9a-f]{64}$)");
    const std::string name = manifest.value(kInstallerNameField, std::string());
    const std::string digest = manifest.value(kInstallerSha256Field, std::string());
    const bool nameValid = std::regex_match(name, installerName);
    if (manifest.contains("signed") && manifest["signed"].is_boolean() && !manifest["signed"].get<bool>())
    {
        auto warning = MakeLabel(L"该版本未经代码签名与公证，Gatekeeper 会拦截安装。请务必核对下面的校验值。",
                                 DocStyle(13.0f, CORETEXT_FONT_WEIGHT_NORMAL, 1.65f, true), TextRole::Danger);
        warning->SetMargin({0.0f, 10.0f, 0.0f, 0.0f});
        column->Add(warning);
    }
    if (std::regex_match(digest, sha256))
    {
        auto label = MakeLabel(L"下载后请核对 SHA256：", DocStyle(13.0f, CORETEXT_FONT_WEIGHT_NORMAL, 1.65f, true),
                               TextRole::Muted);
        label->SetMargin({0.0f, 10.0f, 0.0f, 6.0f});
        column->Add(label);
        const std::wstring file = nameValid ? Widen(name) : L"MetasequoiaIME_macOS_v<版本>.pkg";
        TextStyle code = MonoStyle(11.0f);
        code.lineHeight = 1.5f;
        code.wrap = true;
        column->Add(MakeLabel(L"shasum -a 256 " + file, code, TextRole::Primary));
        auto digestLabel = MakeLabel(Widen(digest), code, TextRole::Primary);
        digestLabel->SetMargin({0.0f, 6.0f, 0.0f, 0.0f});
        column->Add(digestLabel);
    }

    auto actions = std::make_shared<Row>(9.0f);
    actions->SetJustify(Row::Justify::End);
    actions->SetMargin({0.0f, 18.0f, 0.0f, 0.0f});
    auto later = std::make_shared<CssButton>(L"稍后", DialogButtonStyle(false));
    later->SetOnClick([host]() { host->CloseModal(); });
    actions->Add(later);
    if (!mirrorUrl.empty())
    {
        auto mirror = std::make_shared<CssButton>(L"国内镜像下载", DialogButtonStyle(false));
        mirror->SetOnClick([host, model, mirrorUrl]() {
            host->CloseModal();
            model->Post("openExternalUrl", Json(mirrorUrl));
        });
        actions->Add(mirror);
    }
    auto download = std::make_shared<CssButton>(L"前往下载", DialogButtonStyle(true));
    download->SetOnClick([host, model, releaseUrl]() {
        host->CloseModal();
        model->Post("openExternalUrl", Json(releaseUrl));
    });
    actions->Add(download);
    column->Add(actions);
    context.host.ShowModal(column);
}

// 手动检查：只回答「有没有新版本」，新版本由用户自己决定去哪下载。
void CheckForUpdate(PageContext &context, const std::shared_ptr<AboutState> &state)
{
    const auto setStatus = [state](const std::wstring &message, TextRole role) {
        state->status->SetText(message);
        state->status->SetRole(role);
        state->statusBox->SetVisible(!message.empty());
    };
    Version current;
    if (!ParseVersion(kShownVersion, current))
    {
        setStatus(L"无法识别当前版本", TextRole::Danger);
        return;
    }
    state->check->SetDisabled(true);
    state->check->SetText(L"正在检查…");
    setStatus(L"", TextRole::Muted);
    PageContext *ctx = &context;
    const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
    const std::string url = std::string(kUpdateManifestUrl) + "?t=" + std::to_string(stamp);
    RunInBackground(
        context.host.Hwnd(), [url]() { return HttpGet(url); },
        [ctx, state, current, setStatus](const std::string &body) {
            state->check->SetDisabled(false);
            state->check->SetText(L"检查更新");
            const nlohmann::json manifest = nlohmann::json::parse(body, nullptr, false);
            Version latest;
            std::string releaseUrl;
            bool valid = manifest.is_object() && manifest.contains("version") && manifest["version"].is_string() &&
                         manifest.contains("releaseUrl") && manifest["releaseUrl"].is_string();
            if (valid)
            {
                releaseUrl = manifest["releaseUrl"].get<std::string>();
                valid = IsTrustedReleaseUrl(releaseUrl) && ParseVersion(manifest["version"].get<std::string>(), latest);
            }
            if (!valid)
            {
                setStatus(L"检查失败，请稍后重试", TextRole::Danger);
                return;
            }
            if (!ManifestHasMacInstaller(manifest))
            {
                setStatus(L"暂无新的 macOS 版本", TextRole::Accent);
                return;
            }
            if (CompareVersions(latest, current) <= 0)
            {
                setStatus(L"已是最新版本", TextRole::Accent);
                return;
            }
            // mirrorDownloadUrl
            std::string mirror;
            static const std::regex tag(R"(^https://github\.com/metasequoiaime/([\w.-]+)/releases/tag/([\w.+-]+)$)");
            static const std::regex installer(R"(^MetasequoiaIME_macOS_v[\w.-]+\.pkg$)", std::regex::icase);
            std::smatch match;
            const std::string name = manifest.value(kInstallerNameField, std::string());
            if (std::regex_match(releaseUrl, match, tag) && std::regex_match(name, installer))
                mirror = std::string(kDownloadMirrorPrefix) + "https://github.com/metasequoiaime/" + match[1].str() +
                         "/releases/download/" + match[2].str() + "/" + name;
            setStatus(L"发现新版本 v" + Widen(latest.display), TextRole::Accent);
            ShowUpdateDialog(*ctx, latest, releaseUrl, mirror, manifest);
        });
}

// 下载并校验安装包。只在正式版上真正下载，非正式版退回到 CheckForUpdate。
void DownloadUpdate(PageContext &context, const std::shared_ptr<AboutState> &state)
{
    Version current;
    if (!ParseVersion(kShownVersion, current))
    {
        state->status->SetText(L"无法识别当前版本");
        state->status->SetRole(TextRole::Danger);
        state->statusBox->SetVisible(true);
        return;
    }
    // 安装包下载只在正式版上开放。nightly 与 dev 构建点这个按钮仍然要能知道有没有
    // 新版本，但不去下载：它们的清单不由官网提供，下载下来也没有可以比较的版本。
    // 所以非正式版走 CheckForUpdate，结果落在同一块状态文字里。
    if (!update_download::IsReleaseVersion(MSIME_PRODUCT_VERSION))
    {
        CheckForUpdate(context, state);
        return;
    }
    state->check->SetDisabled(true);
    state->check->SetText(L"正在检查…");
    state->status->SetText(L"正在检查更新");
    state->status->SetRole(TextRole::Muted);
    state->statusBox->SetVisible(true);

    PageContext *ctx = &context;
    const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
    const std::string url = std::string(kUpdateManifestUrl) + "?t=" + std::to_string(stamp);
    std::weak_ptr<AboutState> weak = state;
    RunInBackground(
        context.host.Hwnd(), [url]() { return HttpGet(url); },
        [ctx, state, weak, current](const std::string &body) {
            const nlohmann::json manifest = nlohmann::json::parse(body, nullptr, false);
            Version latest;
            std::string releaseUrl;
            bool valid = manifest.is_object() && manifest.contains("version") && manifest["version"].is_string() &&
                         manifest.contains("releaseUrl") && manifest["releaseUrl"].is_string();
            if (valid)
            {
                releaseUrl = manifest["releaseUrl"].get<std::string>();
                valid = IsTrustedReleaseUrl(releaseUrl) && ParseVersion(manifest["version"].get<std::string>(), latest);
            }
            if (!valid)
            {
                FinishUpdateDownload(state, false, L"检查更新失败，请稍后重试");
                return;
            }
            if (!ManifestHasMacInstaller(manifest))
            {
                FinishUpdateDownload(state, true, L"暂无新的 macOS 版本");
                return;
            }
            if (CompareVersions(latest, current) <= 0)
            {
                FinishUpdateDownload(state, true, L"已是最新版本");
                return;
            }

            const std::string name = manifest.value(kInstallerNameField, std::string());
            const std::string digest = manifest.value(kInstallerSha256Field, std::string());
            if (!update_download::IsInstallerName(name) || !update_download::IsSha256Hex(digest))
            {
                // 清单没给可用的包装与摘要，退回到原来那条路：让用户自己去下载页。
                state->check->SetDisabled(false);
                state->check->SetText(L"检查更新");
                state->status->SetText(L"发现新版本 v" + Widen(latest.display) + L"，请在弹窗里选择下载方式");
                state->status->SetRole(TextRole::Accent);
                state->statusBox->SetVisible(true);
                ShowUpdateDialog(*ctx, latest, releaseUrl, std::string(), manifest);
                return;
            }

            state->check->SetText(L"正在下载…");
            state->status->SetText(L"正在下载 v" + Widen(latest.display) + L"，稍等几分钟");
            state->status->SetRole(TextRole::Muted);

            update_download::Request request;
            request.current_version = MSIME_PRODUCT_VERSION;
            request.release_url = releaseUrl;
            request.installer_name = name;
            request.installer_sha256 = digest;
            request.directory = update_download::DefaultDirectory();
            // 下载本身在后台线程上跑，进度只能靠结束后一次性回报，所以把整个下载
            // 放进 RunInBackground 的 work 里；返回一个编码过的结果串交给窗口线程。
            RunInBackground(
                ctx->host.Hwnd(),
                [request]() {
                    const update_download::Result result = update_download::Download(request);
                    if (result.outcome == update_download::Outcome::Ok)
                    {
                        update_download::PruneOldInstallers(request.directory, request.installer_name);
                        // 四段结果：状态、路径、摘要、说明，用换行分隔。
                        return std::string("ok\n") + result.path.string() + "\n" + request.installer_sha256 + "\n";
                    }
                    return std::string("err\n\n\n") + result.message;
                },
                [weak](const std::string &encoded) {
                    const std::shared_ptr<AboutState> locked = weak.lock();
                    if (!locked)
                        return;
                    // 四段：状态、路径、摘要、说明。状态不是 ok 时按失败收尾。
                    const auto next = [&encoded](size_t &start) {
                        const size_t end = encoded.find('\n', start);
                        const std::string field =
                            encoded.substr(start, end == std::string::npos ? std::string::npos : end - start);
                        start = end == std::string::npos ? encoded.size() : end + 1;
                        return field;
                    };
                    size_t cursor = 0;
                    const std::string status = next(cursor);
                    const std::string path = next(cursor);
                    const std::string digest = next(cursor);
                    const std::string note = cursor < encoded.size() ? encoded.substr(cursor) : std::string();
                    if (status == "ok")
                        FinishUpdateDownload(locked, path, digest, note);
                    else
                        FinishUpdateDownload(locked, std::string(), std::string(),
                                             note.empty() ? std::string("下载失败") : note);
                });
        });
}
} // namespace

VisualPtr BuildAboutPage(PageContext &context)
{
    PageBuilder page(L"关于");
    page.SetTitleRole(TextRole::Secondary);
    SettingsModel *model = &context.model;
    const auto openUrl = [model](const std::string &url) { model->Post("openExternalUrl", Json(url)); };

    // `.doc-card.doc-hero`: 52px mark, then eyebrow / title / text / chips, gap 20px.
    {
        auto body = std::make_shared<Column>(4.0f);
        TextStyle eyebrowStyle = DocStyle(kFontCaption, kWeightBold, kLineHeightCaption);
        eyebrowStyle.letterSpacing = eyebrowStyle.size * 0.08f;
        body->Add(MakeLabel(L"MSIME For MacOS", eyebrowStyle, TextRole::Muted));
        auto title = MakeLabel(L"水杉输入法", DocStyle(20.0f, kWeightBold, 24.0f / 20.0f), TextRole::Primary);
        IndexSettingTitle(title, title->GetText());
        body->Add(title);
        body->Add(MakeLabel(L"为现代 macOS 桌面体验打造的开放中文输入法。",
                            DocStyle(kFontBody, kWeightRegular, kLineHeightBody, true), TextRole::Muted));
        auto badges = std::make_shared<msimeui::WrapPanel>(6.0f, 6.0f);
        badges->AddChild(std::make_shared<DocChip>(L"版本 " + Widen(kShownVersion)));
        badges->AddChild(std::make_shared<DocChip>(L"Apple Silicon"));
        badges->AddChild(std::make_shared<DocChip>(L"macOS 13+"));
        badges->SetMargin({0.0f, 6.0f, 0.0f, 0.0f});
        body->Add(badges);
        auto heroRow = std::make_shared<Row>(20.0f);
        heroRow->SetAlign(Row::Align::Center);
        heroRow->Add(std::make_shared<AboutMark>());
        heroRow->Add(body, 1.0f);
        auto heroCard = std::make_shared<PaddedSection>(heroRow, Thickness{24.0f, 20.0f, 24.0f, 20.0f});
        heroCard->SetClipToRounded(true);
        page.AddRaw(heroCard, kPageGap);
    }

    auto state = std::make_shared<AboutState>();
    auto rows = std::make_shared<Column>(0.0f);
    {
        auto left = std::make_shared<Column>(4.0f);
        auto title = MakeLabel(L"当前版本", DocStyle(13.0f, CORETEXT_FONT_WEIGHT_MEDIUM), TextRole::Primary);
        IndexSettingTitle(title, title->GetText());
        left->Add(title);
        auto meta = std::make_shared<Row>(8.0f);
        meta->SetAlign(Row::Align::Center);
        meta->Add(MakeLabel(Widen(kShownVersion), DocStyle(kFontCaption), TextRole::Muted));
        state->status = MakeLabel(L"", DocStyle(kFontCaption), TextRole::Muted);
        state->statusBox = std::make_shared<Hideable>(state->status, false);
        meta->Add(state->statusBox);
        left->Add(meta);
        // <Button variant="outline" size="small">
        CssButton::Style style;
        style.compact = true;
        style.transitionMs = 150.0;
        state->check = std::make_shared<CssButton>(L"检查更新", style);
        PageContext *ctx = &context;
        std::weak_ptr<AboutState> weak = state;
        state->check->SetOnClick([ctx, weak]() {
            if (auto locked = weak.lock())
                DownloadUpdate(*ctx, locked);
        });
        rows->Add(std::make_shared<PaddedRow>(std::make_shared<SettingRow>(left, state->check),
                                              Thickness{20.0f, 14.0f, 20.0f, 14.0f}, 64.0f, false));
    }
    // 自动下载是一个独立设置行，不塞进上面的按钮行：它改的是后台行为，和「现在检查一次」
    // 是两件事。只有正式版参与自动更新，dev 与 nightly 渲染出来只会是个勾了也没用的开关。
    if (kMacInstallerPublished && update_download::IsReleaseVersion(MSIME_PRODUCT_VERSION))
    {
        auto left = std::make_shared<Column>(4.0f);
        auto title = MakeLabel(L"自动下载更新", DocStyle(13.0f, CORETEXT_FONT_WEIGHT_MEDIUM), TextRole::Primary);
        const std::wstring detailText =
            L"发现新版本时由输入法后台下载并校验，下载完成后在这里提示安装，不会弹窗打扰";
        IndexSettingTitle(title, title->GetText(), detailText);
        left->Add(title);
        auto detail =
            MakeLabel(detailText, DocStyle(kFontCaption, kWeightRegular, 1.55f, true), TextRole::Muted);
        left->Add(detail);
        // 后台进度：Server 每收到一块数据就更新一次 progress.txt，这里定时读。
        // 页面不显示时定时器也会继续跑，但只读一个小文件，不值得为它做启停。
        auto progressLabel = MakeLabel(L"", DocStyle(kFontCaption), TextRole::Muted);
        auto progressBox = std::make_shared<Hideable>(progressLabel, false);
        left->Add(progressBox);
        // 下载好之后的「立即安装」。走和「检查更新」同一条路：重新取清单拿摘要，发现
        // 数据目录里已有这一版就直接核对、拉起安装程序，不会再下一遍。清单在这期间换成
        // 了更新的版本时，它会去下那个更新的版本，这正是想要的结果。
        CssButton::Style installStyle;
        installStyle.look = CssButton::Look::Accent;
        // 比「检查更新」小一号：它挂在说明文字下面，是行内的次级动作。
        installStyle.compact = true;
        installStyle.transitionMs = 150.0;
        state->install = std::make_shared<CssButton>(L"立即安装", installStyle);
        {
            PageContext *ctx = &context;
            std::weak_ptr<AboutState> weakState = state;
            state->install->SetOnClick([ctx, weakState]() {
                const std::shared_ptr<AboutState> locked = weakState.lock();
                if (locked && !locked->install->IsDisabled())
                    DownloadUpdate(*ctx, locked);
            });
        }
        auto installBox = std::make_shared<Hideable>(state->install, false);
        installBox->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        left->Add(installBox);
        // 只持有弱引用：timer 每跑一次就拿一次标签，页面没了就不再碰它，也不会拖住页面。
        std::weak_ptr<Label> weakLabel = progressLabel;
        std::weak_ptr<Hideable> weakBox = progressBox;
        std::weak_ptr<Hideable> weakInstallBox = installBox;
        SettingsModel *modelPtr = &context.model;
        const auto refresh = [modelPtr, weakLabel, weakBox, weakInstallBox]() {
            const std::shared_ptr<Label> label = weakLabel.lock();
            const std::shared_ptr<Hideable> box = weakBox.lock();
            const std::shared_ptr<Hideable> install = weakInstallBox.lock();
            if (!label || !box || !install)
                return false;
            update_channel::DownloadProgress progress = update_channel::ReadProgress();
            if (progress.state != update_channel::DownloadProgress::State::Idle &&
                !IsNewerThanCurrent(progress.version))
                progress.state = update_channel::DownloadProgress::State::Idle;
            if (!modelPtr->GetBool("appearance.auto_download_update", false))
                progress.state = update_channel::DownloadProgress::State::Idle;
            install->SetVisible(progress.state == update_channel::DownloadProgress::State::Ready);
            std::wstring text;
            TextRole role = TextRole::Muted;
            switch (progress.state)
            {
            case update_channel::DownloadProgress::State::Downloading: {
                text = L"正在下载 v" + Widen(progress.version);
                if (progress.total > 0)
                {
                    const auto percent = static_cast<unsigned>(progress.received * 100 / progress.total);
                    text += L"：" + std::to_wstring(percent) + L"%";
                }
                else if (progress.received > 0)
                {
                    text += L"：" + std::to_wstring(progress.received / (1024 * 1024)) + L" MB";
                }
                break;
            }
            case update_channel::DownloadProgress::State::Ready:
                text = L"新版本 v" + Widen(progress.version) + L" 已下载并通过校验，点击「立即安装」开始更新";
                role = TextRole::Accent;
                break;
            case update_channel::DownloadProgress::State::Failed:
                text = L"上次自动下载失败：" + Widen(progress.reason);
                role = TextRole::Danger;
                break;
            case update_channel::DownloadProgress::State::Idle:
            default:
                break;
            }
            label->SetText(text);
            label->SetRole(role);
            box->SetVisible(!text.empty());
            return true;
        };
        refresh();
        state->progressTimer = std::make_unique<UiTimer>(context.host.Hwnd(), 1000, [refresh]() { refresh(); });
        context.OnConfig([refresh]() { refresh(); });
        rows->Add(std::make_shared<PaddedRow>(
            std::make_shared<SettingRow>(
                left, BindToggle(context, "appearance.auto_download_update", [refresh](bool) { refresh(); })),
            Thickness{20.0f, 14.0f, 20.0f, 14.0f}, 64.0f, true));
    }
    auto versionCard = std::make_shared<PaddedSection>(rows, Thickness{0.0f, 0.0f, 0.0f, 0.0f});
    versionCard->SetClipToRounded(true);
    page.AddRaw(versionCard, kPageGap);

    struct Link
    {
        std::string_view icon;
        const wchar_t *title;
        const wchar_t *detail;
        const char *url;
    };
    const Link documents[] = {
        {icons::kGlobe, L"官网", L"msime.app", kWebsiteUrl},
        {icons::kFileText, L"开源许可协议", nullptr, kLicenseUrl},
        {icons::kShieldCheck, L"隐私政策", nullptr, kPrivacyUrl},
    };
    auto links = std::make_shared<Column>(0.0f);
    for (size_t i = 0; i < std::size(documents); ++i)
    {
        const std::string url = documents[i].url;
        links->Add(std::make_shared<DocLinkRow>(
            std::string(documents[i].icon), documents[i].title,
            documents[i].detail ? documents[i].detail : L"", i > 0, [openUrl, url]() { openUrl(url); }));
    }
    auto linksCard = std::make_shared<PaddedSection>(links, Thickness{0.0f, 0.0f, 0.0f, 0.0f});
    linksCard->SetClipToRounded(true);
    page.AddRaw(linksCard, kPageGap);

    // The button's handler only holds the state weakly (the state holds the button), so
    // the page has to own it or the first click finds it gone.
    return std::make_shared<OwnerBox>(page.Build(), state);
}
} // namespace native_settings
