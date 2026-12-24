#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_page_host_mac.h"

#include "msimeui/mac/HostWindow.h"

#include "settings/mac/settings_dialogs_mac.h"

#include <filesystem>
#include <regex>

namespace native_settings
{
namespace
{
struct BackupState
{
    std::shared_ptr<Button> export_button;
    std::shared_ptr<Button> import_button;
    bool busy = false;
};

constexpr wchar_t kProxyHint[] =
    L"仅支持 HTTP 代理，格式为「主机:端口」，如 127.0.0.1:7890；Clash、v2rayN 等客户端的 HTTP/混合端口均可";

bool IsValidProxyServer(const std::wstring &value)
{
    static const std::wregex pattern(LR"(^(?:http://)?(\[[0-9a-f:.]+\]|[a-z0-9._-]+):(\d{1,5})/*$)", std::regex::icase);
    std::wstring trimmed = value;
    trimmed.erase(0, trimmed.find_first_not_of(L" \t"));
    trimmed.erase(trimmed.find_last_not_of(L" \t") + 1);
    std::wsmatch match;
    if (!std::regex_match(trimmed, match, pattern))
        return false;
    const int port = std::stoi(match[2].str());
    return port >= 1 && port <= 65535;
}

std::wstring Trim(std::wstring text)
{
    text.erase(0, text.find_first_not_of(L" \t\r\n"));
    const size_t end = text.find_last_not_of(L" \t\r\n");
    text.erase(end == std::wstring::npos ? 0 : end + 1);
    return text;
}

std::shared_ptr<Label> Description(std::wstring text)
{
    return MakeFadedCaption(std::move(text));
}

// <Button color="primary"> / <Button variant="outline">, medium.
CssButton::Style DefaultImeButtonStyle(bool primary)
{
    CssButton::Style style;
    style.look = primary ? CssButton::Look::Accent : CssButton::Look::Secondary;
    style.minWidth = 0.0f;
    style.transitionMs = 150.0;
    return style;
}

// <Card>: children 8px apart (the card itself comes from PageBuilder::AddSection).
std::shared_ptr<Column> CardColumn()
{
    return std::make_shared<Column>(8.0f);
}

// <View gap={1}>: the card title over its captions, 4px apart.
std::shared_ptr<Column> TitleBlock(std::wstring title, std::initializer_list<std::wstring> captions)
{
    auto column = std::make_shared<Column>(4.0f);
    column->Add(MakeTitle(std::move(title)));
    for (const auto &caption : captions)
        column->Add(MakeFadedCaption(caption));
    return column;
}

// `.default-ime-status[data-kind]`
void SetStatus(Label &label, const std::wstring &message, const char *kind)
{
    label.SetText(message);
    if (std::string(kind) == "success")
        label.SetRole(TextRole::Accent);
    else if (std::string(kind) == "error")
        label.SetRole(TextRole::Danger);
    else
        label.SetRole(TextRole::Muted);
}

// `label.network-proxy-server`: 12px/500 caption over the input, gap 7px, max 360px.
std::shared_ptr<Column> FieldWithCaption(const std::wstring &caption, const std::shared_ptr<StyledInput> &input,
                                         bool capWidth = true)
{
    TextStyle style = CaptionStyle();
    style.weight = CORETEXT_FONT_WEIGHT_MEDIUM;
    auto column = std::make_shared<Column>(6.0f);
    column->Add(MakeLabel(caption, style, TextRole::Muted));
    column->Add(input);
    if (capWidth)
        column->SetMaxWidth(360.0f);
    return column;
}

// Re-queries a system status whenever the advanced page comes back into view or the window
// regains focus (the user may just have returned from the system settings).
class VisibilityWatch
{
  public:
    VisibilityWatch(HWND hwnd, std::function<bool()> visible, std::function<void()> refresh)
        : visible_(std::move(visible)), refresh_(std::move(refresh)), timer_(hwnd, 400, [this, hwnd]() {
              const bool now = visible_() && IsWindowVisible(hwnd) && IsHostWindowForeground(msimeui::mac::GetNSWindow(hwnd));
              if (now && !was_)
                  refresh_();
              was_ = now;
          })
    {
    }

  private:
    std::function<bool()> visible_;
    std::function<void()> refresh_;
    bool was_ = true;
    UiTimer timer_;
};

struct AdvancedState
{
    std::shared_ptr<BackupState> backup;
    // default IME
    std::shared_ptr<CssButton> setDefault;
    std::shared_ptr<Label> defaultStatus;
    std::map<std::string, std::string> defaultPending;
    // proxy
    RadioGroup proxyModes;
    std::shared_ptr<StyledInput> proxyServer;
    std::shared_ptr<Label> proxyStatus;
    std::string proxyMode = "system";
    bool proxyInvalid = false;
    std::unique_ptr<VisibilityWatch> watch;
};

std::wstring DescribeDefaultIme(const Json &response)
{
    if (response.value("isDefault", false))
        return L"水杉已是默认输入法";
    if (response.contains("enabled") && response["enabled"].is_boolean() && !response["enabled"].get<bool>())
        return L"水杉不在当前用户的输入法列表中，设为默认时会自动添加并选中";
    return L"水杉已添加，但不是当前选中的输入法";
}

void RefreshProxyState(AdvancedState &state)
{
    const bool custom = state.proxyMode == "custom";
    state.proxyServer->SetDisabled(!custom);
    if (custom && Trim(state.proxyServer->GetText()).empty())
    {
        state.proxyStatus->SetText(L"请填写代理地址；未填写时按「跟随系统代理设置」处理");
        state.proxyStatus->SetRole(TextRole::Danger);
    }
    else if (!state.proxyInvalid)
    {
        state.proxyStatus->SetText(kProxyHint);
        state.proxyStatus->SetRole(TextRole::Muted);
    }
}

void SetBackupBusy(const std::shared_ptr<BackupState> &state, const bool busy)
{
    if (!state)
        return;
    state->busy = busy;
    if (state->export_button)
        state->export_button->SetDisabled(busy);
    if (state->import_button)
        state->import_button->SetDisabled(busy);
}

// macOS：IFileSaveDialog / IFileOpenDialog → NSSavePanel / NSOpenPanel（settings/mac/settings_dialogs_mac.h）。
std::filesystem::path PickBackupDestination(HWND owner)
{
    return settings_mac::PromptSaveFile(owner, L"导出用户数据", L"水杉-用户数据.zip", {"zip"});
}

std::filesystem::path PickBackupSource(HWND owner)
{
    return settings_mac::PromptOpenFile(owner, L"导入用户数据", {"zip"});
}
} // namespace

VisualPtr BuildAdvancedPage(PageContext &context)
{
    PageBuilder page(L"高级");
    SettingsModel *model = &context.model;
    auto state = std::make_shared<AdvancedState>();

    // 默认输入法
    {
        auto left = std::make_shared<Column>(4.0f);
        left->Add(MakeTitle(L"默认输入法"));
        left->Add(
            Description(L"设为默认后，水杉会加入系统设置「键盘 → 输入法」列表并被选为当前输入法。"
                        L"不会改动语言顺序和界面语言"));
        state->defaultStatus = Description(L"正在检查…");
        state->defaultStatus->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        left->Add(state->defaultStatus);
        state->setDefault = std::make_shared<CssButton>(L"设为默认", DefaultImeButtonStyle(true));
        state->setDefault->SetDisabled(true);
        auto system = std::make_shared<CssButton>(L"系统设置", DefaultImeButtonStyle(false));
        auto actions = std::make_shared<Row>(8.0f);
        actions->Add(state->setDefault);
        actions->Add(system);
        auto row = std::make_shared<Row>(20.0f);
        row->SetAlign(Row::Align::Center);
        row->Add(left, 1.0f);
        row->Add(actions);
        page.AddSection(row);

        std::weak_ptr<AdvancedState> weak = state;
        const auto post = [model, weak](const std::string &action) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const std::string id = model->NewRequestId("default-ime");
            locked->defaultPending[id] = action;
            model->Post("defaultImeRequest", Json{{"requestId", id}, {"action", action}});
        };
        state->setDefault->SetOnClick([weak, post]() {
            if (auto locked = weak.lock())
            {
                locked->setDefault->SetDisabled(true);
                locked->setDefault->SetText(L"正在设置…");
                SetStatus(*locked->defaultStatus, L"正在设置…", "idle");
            }
            post("setDefault");
        });
        system->SetOnClick([post]() { post("openSystemSettings"); });
        context.OnMessage("defaultImeResponse", [weak](const Json &response) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const auto it = locked->defaultPending.find(response.value("requestId", std::string()));
            if (it == locked->defaultPending.end())
                return;
            const std::string action = it->second;
            locked->defaultPending.erase(it);
            const bool isDefault = response.value("isDefault", false);
            if (action == "setDefault")
                locked->setDefault->SetText(L"设为默认");
            locked->setDefault->SetDisabled(isDefault);
            const std::wstring message = Widen(response.value("message", std::string()));
            if (action == "setDefault" && !response.value("ok", false))
                SetStatus(*locked->defaultStatus, message.empty() ? L"设置失败，请点击「系统设置」手动选择" : message,
                          "error");
            else if (action == "setDefault")
                SetStatus(*locked->defaultStatus, message.empty() ? DescribeDefaultIme(response) : message, "success");
            else
                SetStatus(*locked->defaultStatus, DescribeDefaultIme(response), isDefault ? "success" : "idle");
        });
        post("status");
    }

    // 网络代理
    {
        auto column = CardColumn();
        column->Add(TitleBlock(L"网络代理", {L"云输入、语法模型下载、AI 联想、翻译和语音识别等联网功能共用"}));
        auto options = std::make_shared<Column>(0.0f);
        const std::pair<const char *, const wchar_t *> modes[] = {
            {"system", L"跟随系统代理设置"}, {"none", L"不使用代理（直连）"}, {"custom", L"使用自定义 HTTP 代理"}};
        for (size_t i = 0; i < std::size(modes); ++i)
        {
            if (i > 0)
                options->Add(std::make_shared<Divider>(Divider::Kind::Option));
            auto radio = state->proxyModes.Add(modes[i].second, modes[i].first);
            radio->SetInnerPadding(RadioOption::kListRowPadding);
            radio->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
            options->Add(radio);
        }
        state->proxyModes.SetValue("system");
        column->Add(options);
        state->proxyServer = std::make_shared<StyledInput>(L"127.0.0.1:7890", 12.0f);
        auto field = FieldWithCaption(L"代理地址", state->proxyServer);
        field->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        column->Add(field);
        state->proxyStatus = Description(kProxyHint);
        column->Add(state->proxyStatus);
        page.AddSection(column);

        std::weak_ptr<AdvancedState> weak = state;
        state->proxyModes.SetOnChanged([model, weak](const std::string &value) {
            auto locked = weak.lock();
            if (!locked)
                return;
            locked->proxyMode = value;
            model->Update("network.proxy_mode", value);
            RefreshProxyState(*locked);
        });
        state->proxyServer->SetOnCommit([model, weak](const std::wstring &text) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const std::wstring value = Trim(text);
            if (!value.empty() && !IsValidProxyServer(value))
            {
                locked->proxyInvalid = true;
                locked->proxyServer->SetInvalid(true);
                locked->proxyStatus->SetText(
                    L"代理地址格式不正确：应为「主机:端口」，如 127.0.0.1:7890（不支持 socks5://）");
                locked->proxyStatus->SetRole(TextRole::Danger);
                return;
            }
            locked->proxyInvalid = false;
            locked->proxyServer->SetInvalid(false);
            model->Update("network.proxy_server", Narrow(value));
            RefreshProxyState(*locked);
        });
        context.OnConfig([model, weak]() {
            auto locked = weak.lock();
            if (!locked)
                return;
            const std::string mode = model->GetString("network.proxy_mode");
            if (mode == "system" || mode == "none" || mode == "custom")
            {
                locked->proxyMode = mode;
                locked->proxyModes.SetValue(mode);
            }
            if (const Json *server = model->Find("network.proxy_server");
                server && server->is_string() && !locked->proxyServer->IsFocused())
            {
                locked->proxyServer->SetText(Widen(server->get<std::string>()));
                locked->proxyInvalid = false;
                locked->proxyServer->SetInvalid(false);
            }
            RefreshProxyState(*locked);
        });
        RefreshProxyState(*state);
    }

    // 输入法进程与设置窗口
    {
        Dropdown::Options linger;
        linger.minWidth = 150.0f;
        linger.matchToggleWidth = true;
        auto restart = std::make_shared<Button>(L"重启", ButtonKind::Secondary);
        std::weak_ptr<Button> weakRestart = restart;
        restart->SetOnClick([model, weakRestart]() {
            // 按钮在收到宿主的 restartServerDone 之前保持禁用，
            // 防止连点排队；这里不自己起定时器，窗口隐藏时它会随窗口一起失效。
            auto button = weakRestart.lock();
            if (!button || button->IsDisabled())
                return;
            button->SetDisabled(true);
            button->SetText(L"重启中…");
            model->Post("restartServer");
        });
        context.OnMessage("restartServerDone", [weakRestart](const Json &) {
            if (auto button = weakRestart.lock())
            {
                button->SetDisabled(false);
                button->SetText(L"重启");
            }
        });
        page.AddSection(MakeRows({
            MakeRow(L"重启输入法进程", L"立即重启输入法后台进程，使需要重启的设置生效。", restart),
            MakeRow(L"设置窗口后台驻留",
                    L"关闭设置窗口后在后台保留一段时间，期间重新打开无需等待加载；驻留越久占用内存越久。",
                    BindDropdown(context, "appearance.settings_window_linger",
                                 Options({{"off", L"关闭后立即退出"},
                                          {"1m", L"1 分钟"},
                                          {"5m", L"5 分钟"},
                                          {"10m", L"10 分钟"},
                                          {"30m", L"30 分钟"},
                                          {"60m", L"1 小时"},
                                          {"forever", L"一直驻留"}}),
                                 linger)),
        }));
    }

    page.AddSection(MakeRow(L"启动动画",
                            L"打开设置窗口时先在窗口中央显示齿轮图标，再淡入主界面。关闭后只短暂显示纯色背景。",
                            BindToggle(context, "appearance.settings_launch_animation")));
    {
        auto openLogs = std::make_shared<Button>(L"打开日志目录", ButtonKind::Secondary);
        openLogs->SetOnClick([model]() { model->Post("openLogDirectory"); });
        page.AddSection(MakeRow(
            L"日志文件", L"复现一次后打开日志文件夹，发送最近生成的那份文件。最多保留最近 10 个文件，旧的自动删除。",
            openLogs));
    }
    // DR Dict 词典联动：总开关管候选右键菜单的「查词典」，两个快捷键各自另有开关，总开关关着时置灰。
    {
        auto candidateHotkey = BindToggle(context, "dr_dict.lookup_candidate_ctrl_shift_enter");
        auto preeditHotkey = BindToggle(context, "dr_dict.lookup_preedit_ctrl_alt_enter");
        auto englishBrief = BindToggle(context, "dr_dict.english_popup");
        page.AddSection(MakeRows({
            MakeRow(L"DR Dict 词典联动",
                    L"在候选的右键菜单中增加「查词典」，在 DR Dict 的弹窗中查询该候选。需要安装 DR Dict "
                    L"并至少运行过一次；DR Dict 没在运行时会自动启动它。",
                    BindToggle(context, "dr_dict.enabled")),
            MakeRow(L"Ctrl+Shift+Enter 查询高亮候选",
                    L"有候选时按下，在 DR Dict 中查询当前高亮的候选，并像按 Esc "
                    L"一样清掉当前输入，不上屏。开启上面的词典联动后生效。",
                    candidateHotkey),
            MakeRow(L"Ctrl+Option+Enter 查询预编辑",
                    L"候选窗显示时按下，在 DR Dict 中查询当前输入的原始字母（例如英文单词），并像按 Esc "
                    L"一样清掉当前输入，不上屏。候选窗不显示时不拦截。开启上面的词典联动后生效。",
                    preeditHotkey),
            MakeRow(L"英文候选旁显示 DR Dict 释义",
                    L"英文候选模式下，把 DR Dict 的查词弹窗贴在候选窗右边（右边放不下时贴左边），随高亮的候选"
                    L"显示它在词典里的音标与释义；弹窗不抢输入焦点，候选窗关闭时一起收起。只在 DR Dict 运行时"
                    L"显示，不会启动它。开启上面的词典联动后生效。",
                    englishBrief),
        }));
        SettingsModel *dictModel = &context.model;
        std::weak_ptr<ToggleSwitch> weakCandidate = candidateHotkey;
        std::weak_ptr<ToggleSwitch> weakPreedit = preeditHotkey;
        std::weak_ptr<ToggleSwitch> weakBrief = englishBrief;
        context.OnConfig([dictModel, weakCandidate, weakPreedit, weakBrief]() {
            const bool disabled = !dictModel->GetBool("dr_dict.enabled");
            if (auto toggle = weakCandidate.lock())
                toggle->SetDisabled(disabled);
            if (auto toggle = weakPreedit.lock())
                toggle->SetDisabled(disabled);
            if (auto toggle = weakBrief.lock())
                toggle->SetDisabled(disabled);
        });
    }

    // 用户数据备份：导出不停 Server，导入先完整校验再停机应用。
    {
        auto backup = std::make_shared<BackupState>();
        state->backup = backup;
        auto export_button = std::make_shared<Button>(L"导出…", ButtonKind::Secondary);
        auto import_button = std::make_shared<Button>(L"导入…", ButtonKind::Secondary);
        backup->export_button = export_button;
        backup->import_button = import_button;
        auto include_models = std::make_shared<ToggleSwitch>(true);
        const HWND owner = context.host.Hwnd();
        std::weak_ptr<BackupState> weak_backup = backup;
        export_button->SetOnClick([model, owner, weak_backup, include_models]() {
            const std::shared_ptr<BackupState> current = weak_backup.lock();
            if (!current || current->busy)
                return;
            const std::filesystem::path destination = PickBackupDestination(owner);
            if (destination.empty())
                return;
            SetBackupBusy(current, true);
            model->Post("userDataBackupRequest", Json{{"action", "export"},
                                                      {"path", destination.string()},
                                                      {"includeModels", include_models->IsChecked()}});
        });
        import_button->SetOnClick([model, owner, weak_backup]() {
            const std::shared_ptr<BackupState> current = weak_backup.lock();
            if (!current || current->busy)
                return;
            const std::filesystem::path source = PickBackupSource(owner);
            if (source.empty())
                return;
            const bool answer = settings_mac::ShowAlert(
                owner,
                L"导入会先停止输入法后台进程，并把将被覆盖的配置、统计、皮肤和模型备份到数据目录的 "
                L".backup-before-import。词库只合并条目，不会替换现有数据库。\n\n继续导入吗？",
                L"导入用户数据", settings_mac::AlertButtons::OkCancel, settings_mac::AlertStyle::Warning);
            if (!answer)
                return;
            SetBackupBusy(current, true);
            model->Post("userDataBackupRequest", Json{{"action", "import"}, {"path", source.string()}});
        });
        context.OnMessage("userDataBackupDone", [weak_backup, host = &context.host](const Json &message) {
            const std::shared_ptr<BackupState> current = weak_backup.lock();
            if (!current)
                return;
            SetBackupBusy(current, false);
            const bool ok = message.contains("ok") && message["ok"].is_boolean() && message["ok"].get<bool>();
            const std::string text = message.contains("message") && message["message"].is_string()
                                         ? message["message"].get<std::string>()
                                         : std::string(ok ? "操作完成" : "操作失败");
            host->ShowToast(Widen(text), ok);
        });
        page.AddSection(MakeRows({
            MakeRow(L"导出用户数据", L"把配置、统计、用户皮肤、用户词条和模型打包成 ZIP。导出时输入法继续运行。",
                    export_button),
            MakeRow(L"包含已下载模型",
                    L"勾选时把数据目录 models/ 下的模型一起打包；导入按 ZIP 内容恢复，没有模型条目的 ZIP "
                    L"不会删除本地已有模型。",
                    include_models),
            MakeRow(L"导入用户数据", L"先完整校验 ZIP，通过后才停止输入法并覆盖文件；词库只合并条目。", import_button),
        }));
    }

    auto root = std::make_shared<OwnerBox>(page.Build(), state);
    std::weak_ptr<msimeui::Visual> weakRoot = root;
    std::weak_ptr<AdvancedState> weakState = state;
    state->watch = std::make_unique<VisibilityWatch>(
        context.host.Hwnd(),
        [weakRoot]() {
            auto locked = weakRoot.lock();
            return locked && locked->GetParentVisual() != nullptr;
        },
        [model, weakState]() {
            auto locked = weakState.lock();
            if (!locked)
                return;
            bool busy = false;
            for (const auto &entry : locked->defaultPending)
                busy = busy || entry.second == "setDefault";
            if (!busy)
            {
                const std::string id = model->NewRequestId("default-ime");
                locked->defaultPending[id] = "status";
                model->Post("defaultImeRequest", Json{{"requestId", id}, {"action", "status"}});
            }
        });
    return root;
}
} // namespace native_settings
