> **WIP: work in progress** — 本项目仍在开发中，功能和接口随时可能变化，尚未发布正式版本。

# 水杉（msime-macos）

输入法使用 InputMethodKit 接入 macOS。输入引擎、会话和界面控件使用 C++，`msimeui` 通过 Quartz、CoreText 和 ImageIO 自绘。主应用包含设置程序，两者通过本机消息通道通信。

## 安装

需要 Apple 芯片的 Mac 和 macOS 13 或更新版本，不需要管理员密码。在 [Releases](https://github.com/metasequoiaime/msime-macos/releases) 选择一种下载：

| 文件 | 适合 | 安装方式 |
|---|---|---|
| `.pkg` | 大多数人 | 双击，按提示安装 |
| `.zip`（v0.1.1 之后的版本提供） | 使用 AI agent 或终端的人 | 运行里面的 `install.sh` |

**为什么会被 macOS 拦下**：文件名带 `-local` 的版本没有 Developer ID 签名，也没有经过 Apple 公证。双击 `.pkg` 出现无法验证的提示时，关闭提示，打开「系统设置 → 隐私与安全性」，在页面下方找到这个安装包，点「仍要打开」。部分电脑上系统仍可能拒绝加载输入法。

### 让 AI agent 帮你安装

把下面这段话发给能在你的 Mac 上运行命令的 agent（如 Claude Code）：

```text
请按照 https://github.com/metasequoiaime/msime-macos/blob/main/macos/installer/zip/INSTALL.md 的说明，帮我安装水杉输入法。安装前先告诉我会做哪些改动。
```

也可以自己动手：核对 SHA-256 并解压后，在解压出来的文件夹里运行 `sh install.sh`。脚本会校验应用的签名，安装到 `~/Library/Input Methods`，再注册并启用输入法，升级时保留设置和词库。它复制应用时会去掉系统的下载隔离标记，因此不会出现上面的拦截提示；请只安装从本项目 Releases 下载并核对过的文件。

重新登录，以及允许麦克风等权限，需要你自己操作。卸载时先切换到其他输入法，再运行 `sh uninstall.sh`。完整步骤和常见问题见 [安装说明](macos/installer/zip/INSTALL.md)。

## 构建和验证

需要 macOS、Xcode 命令行工具、CMake 3.25 或更新版本、Ninja、Boost 头文件和 Python 3。首次构建需要联网获取固定版本的 Zstandard。离线包还会下载并校验发布词库和注音源数据。建议在已登录的图形桌面运行截图验证。

```sh
brew install cmake ninja boost python
BUILD_TESTS=1 BUNDLE_DICTIONARIES=1 scripts/build.sh
MSIME_TEST_DICT_SOURCE="$PWD/build-release/factory-dictionaries" \
METASEQUOIA_ZHUYIN_DB_PATH="$PWD/build-release/factory-dictionaries/msime-zhuyin.db" \
ctest --test-dir build-release -j 6 --output-on-failure
scripts/verify-macos.sh
```

设置 `MSIME_NETWORK_TESTS=1` 可额外执行真实云候选请求。`scripts/verify-macos.sh` 检查签名、架构对应的最低系统版本、动态库依赖、临时中文目录下的首次和重复启动、配置和用户词库保留情况，然后把界面截图写入 `build-release/preview-*`。这个检查不会注册输入源。

项目仅支持 Apple Silicon（arm64），最低系统版本为 macOS 13。运行 `scripts/package-arm64.sh` 会构建并验证离线应用，生成 `build-release/msime-macos-arm64.zip` 和对应的 SHA-256 校验文件。ZIP 只包含应用，开发用输入源工具保留在 `build-release/app/`。

发版前还要在真实应用里测一轮，功能清单和步骤见 [发版测试](docs/release-testing.md)：

```sh
# 只能在虚拟机或单独的 macOS 测试账户里跑，见 docs/release-testing.md
scripts/test-apps.py                      # 文本编辑、浏览器、VS Code、终端，占用键盘约 10～15 分钟
scripts/test-apps.py --apps chrome --cases SP
```

## 打包安装包（.pkg 和 .zip）

```sh
scripts/package-pkg.sh 1.0.0            # 正式包：签名并公证，可以发给用户
scripts/package-pkg.sh 1.0.0 --local    # 本机试装包，不能发给用户
```

脚本依次完成构建、单元测试、应用包检查、签名、打包和公证，产物是 `build-release/MetasequoiaIME_macOS_v<版本>.pkg`、`.zip` 和各自的 `.sha256`。两种包里是同一个已签名的应用，`.zip` 另带 `macos/installer/zip/` 里的安装脚本和说明，`scripts/test-install-zip.sh` 在临时目录里测试这些脚本。安装包装到当前用户的 `~/Library/Input Methods`，不需要管理员密码，升级时保留设置和词库。

正式包需要加入 Apple Developer Program，每台打包的 Mac 准备一次：

1. 由账号持有人创建 Developer ID Application 和 Developer ID Installer 证书，并装入登录钥匙串（Xcode → Settings → Accounts → Manage Certificates）。
2. 运行 `xcrun notarytool store-credentials msime-notary`，按提示填写 Apple ID、Team ID 和 App 专用密码。

缺少证书或公证凭据，或工作区有未提交的改动时，脚本会在编译前停止。

## 本机安装

默认构建使用临时签名。系统可能拒绝注册临时签名的输入法。可通过 `SIGN_IDENTITY` 指定本机可用的开发者签名身份。开发构建没有经过 Apple 公证。

`scripts/install.sh` 将应用安装到 `~/Library/Input Methods/msime-macos.app`，迁移相同 Bundle ID 的旧版 `MetasequoiaIME.app`，保留另一套「水杉输入法」。安装后脚本用 `open -g` 启动输入法，保持当前应用的焦点。手动启动时请勿加 `-j`，它会连同候选窗一起隐藏。首次安装可能需要重新登录。「系统设置 → 键盘 → 输入法 → 简体中文」下的输入法名称为「水杉」，菜单栏只显示一个彩色水杉 logo 状态项。按 Shift 切换中英文时，光标旁显示输入法自绘的「中」或「英」提示（对应「设置 → 悬浮工具栏 → 光标状态提示」，新安装默认关闭）。配置和学习词库仍保存在 `~/Library/Application Support/metasequoiaime`。

## 功能与验证边界

- 候选窗、菜单、悬浮工具栏、光标状态、手写、表情、屏幕键盘、语音波形、语音结果和设置页使用自绘窗口。截图检查覆盖窗口创建与绘制，真实宿主的焦点切换、选区和光标定位仍需在已启用的输入源中验证。
- 在「设置 → 辅助码」中开启全拼辅助码、双拼末尾辅助码或双拼直接辅助码后，可按组开启「翻页触发辅助码」。对应翻页方式也需要在「快捷键」中开启。用全拼自然码试打时，输入 `ni`、按 `=` 翻页，再输入 `re` 可筛出“你”。连续退格两次会恢复原页和高亮。五组开关默认关闭。
- 英文、五笔、日语、注音词库不随安装包分发，在「设置 → 词库 → 下载词库」里下载或导入，立即生效，不影响已有的用户词条。从旧版升级时，已有的词库原样保留；英文词库可在同一处更新，更新后有九十多万条中文释义。词库包由 `scripts/build-dictionary-packs.py` 生成，其中的中译英来自 [msime-seed-dicts](https://github.com/metasequoiaime/msime-seed-dicts)。
- 五笔提供 86、98 和新世纪三个版本。五笔拼音混输可开启五笔编码提示。词库页跟随当前五笔版本，三版的用户词条、权重和导出文件分开保存。98 与新世纪码表取自 `msime-dictionary` 的 `dict-v2.1.19`。
- 日语候选按假名读音独立调频，默认一次置前。在「设置 → 词库 → 日语词库」中可用罗马字、平假名或片假名查询和编辑词条。批量导入每行按 Tab 分隔词语、读音和可选权重，例如 `東京`、`とうきょう`、`10000`。导出只包含手动添加的词条。
- 注音使用 `msime-zhuyin.db`，标准键位下 `su3cl3` 可选“你好”。词库页支持导入 Rime、LibIME 文本和二进制格式。
- 语音输入支持「macOS 设备端」、本地 sherpa-onnx 模型（`local`）、豆包流式、OpenAI 兼容批量接口（OpenAI / SiliconFlow / Groq / EveryAPI / Mistral）以及可选的在线润色。
- 「macOS 设备端」优先使用 macOS 26 的 `SpeechAnalyzer`，否则回退 `SFSpeechRecognizer`；完全关闭在线润色，系统缺少对应资源时不会切换到云端。首次使用需要语音识别和麦克风权限。语言选「自动」时跟随系统地区设置。
- 本地模型通过独立进程 `msime-voice-local` 识别，输入法进程不加载模型或 sherpa-onnx 运行库。先用 `scripts/fetch_voice_runtime.py --platform macos` 获取固定版本运行库，再按 `resources/local-asr-models.json` 用 `scripts/install-local-voice-model.py install <模型 id> <目录>` 安装模型（写入 `msime-model.json`），最后在设置 → 语音输入 → 本地模型目录里选择该目录。
- 录音设备可在设置 → 语音输入 → 录音设备中选择 CoreAudio 输入设备 UID，留空使用系统默认输入。
- 语音输入快捷键支持右 Option 长按、Control+Command 长按、右 Control+右 Option 长按、长按期间 Space 锁定以及 Control+F9；默认 `commit_mode` 为输入法上屏，模拟键入 / Command+V 需要辅助功能权限。
- Windows 版的 sherpa-onnx 本地模型下载与流式识别、DR Dict macOS 主程序与现有兼容层的 Win32 原生命名迁移仍未完成（输入法侧的查词协议、快捷键、停靠与配置已接入，DR Dict 引擎/CLI 已可在 macOS 编译）；自动更新下载与安装已接入「关于」页。明确不做的 Windows 专有机制见 [docs/AGENTS.md](docs/AGENTS.md)，实现记录见 [移植日志](docs/porting-log.md)。
