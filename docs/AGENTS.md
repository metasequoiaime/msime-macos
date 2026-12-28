# AGENTS.md — msime-macos

本仓是水杉输入法的 macOS 端，使用 InputMethodKit 接入系统，界面由 C++ / Quartz / CoreText 自绘。通用移植约定见 [PORTING.md](PORTING.md)，模块进展见 [porting-log.md](porting-log.md)。

## 严格边界：不要移植 Windows 专有机制

以下能力只属于 Windows / TSF / Win32 生态，macOS 端**明确不做、不再保留兼容壳或废接口**：

- **UI-less 宿主（UI-less / 宿主自绘候选）**：不实现 `UiLess` 管道标志、UI-less 候选页、UI-less 组合帧、只读共享内存候选页、`UiLessCandidatesChanged` 推送，也不在设置页、前端或引擎适配层暴露相关开关。macOS 的候选窗、悬浮工具栏、菜单、面板全部由 `msimeui` 自绘进程内窗口承载。
- **游戏兼容伪装名（`game_compat_name`）**：不实现 TSF profile 名白名单伪装、UAC 提权改注册表、CS2 / Dota 2 兼容开关，设置页也不显示该页或该项。
- **语言栏（Language Bar）**、**mintty 键盘钩子**、**TSF Display Attribute GUID / ITfThreadMgr 事件 sink**、**Win32 `SendInput` 智能标点回写**、**Win+Space 输入法 profile 图标（`profile_icon`）**：macOS 没有对应机制，不移植也不做模拟实现。
- **TSF / Win32 进程模型**：不恢复独立 Server 进程、命名管道、Aux 管道、Watchdog、隐藏消息窗口或全局热键钩子；macOS 使用进程内 server 线程 + IMK 前端 + `CFMessagePort`。
- **设置窗口旧版 WebView2 渲染路径**：设置窗口只用 `msimeui` 原生自绘。唯一的 WebView 例外是独立的「水杉词典（DR Dict）」窗口，见 `docs/dr-dict.md`。

## 明确要做的 macOS 能力

- IMK 输入控制器、进程内 IPC/worker、候选窗与悬浮工具栏、表情/手写/屏幕键盘面板、语音输入（豆包流式、在线转写、macOS 设备端 Speech、sherpa-onnx 本地模型）、设置程序、DR Dict 词典联动。
- 与 `msime-windows` 共享的引擎契约、候选策略、配置与词库行为需要逐项对齐；遇到平台差异时按 macOS 语义实现并在 `porting-log.md` 记录。

## 代码与构建约定

- 业务逻辑用 C++，AppKit / IMK / WebKit 只放在薄的 `.mm` 胶水层。
- 禁止重新引入 `uiless`、`game_compat`、`profile_icon`、`LanguageBar`、`mintty` 等 Windows 专有符号；CI/评审看到应直接拒绝。
- 新增配置键必须同时更新 `resources/default_config/config.default.toml`、`server/assets/config/config.toml` 和设置页映射。
- 发版前按 [release-testing.md](release-testing.md) 在真实应用里完整测一轮；改动输入、候选窗或焦点相关代码后，至少用 `scripts/test-apps.py --cases <编号>` 测受影响的用例。只能在虚拟机或单独的 macOS 测试账户里跑，不要为了绕过限制在日常账户里建标记文件。
- 不在微信、QQ、企业微信等聊天软件里做自动化测试（可能触发封号），只列步骤让人手动测；用户的常驻应用（代理等）不退出、不改设置。
- 新增用户可见的功能时，在 release-testing.md 的功能清单里加一行。
- 提交信息用 `type(scope): 摘要`，不要添加 AI 生成标记。
