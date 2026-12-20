> **WIP: work in progress** — 本项目仍在开发中，功能和接口随时可能变化，尚未发布正式版本。

# 水杉（msime-macos）

输入法使用 InputMethodKit 接入 macOS。输入引擎、会话和界面控件使用 C++，`msimeui` 通过 Quartz、CoreText 和 ImageIO 自绘。主应用包含设置程序，两者通过本机消息通道通信。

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

## 本机安装

默认构建使用临时签名。系统可能拒绝注册临时签名的输入法。可通过 `SIGN_IDENTITY` 指定本机可用的开发者签名身份。开发构建没有经过 Apple 公证。

`scripts/install.sh` 将应用安装到 `~/Library/Input Methods/msime-macos.app`，迁移相同 Bundle ID 的旧版 `MetasequoiaIME.app`，保留另一套「水杉输入法」。安装后脚本用 `open -g` 启动输入法，保持当前应用的焦点。手动启动时请勿加 `-j`，它会连同候选窗一起隐藏。首次安装可能需要重新登录。「系统设置 → 键盘 → 输入法 → 简体中文」下的输入法名称为「水杉」，菜单栏只显示一个彩色水杉 logo 状态项。按 Shift 切换中英文时，光标旁显示输入法自绘的「中」或「英」提示（对应「设置 → 悬浮工具栏 → 光标状态提示」，默认开启）。配置和学习词库仍保存在 `~/Library/Application Support/metasequoiaime`。

## 功能与验证边界

- 候选窗、菜单、悬浮工具栏、光标状态、手写、表情、屏幕键盘、语音波形、语音结果和设置页使用自绘窗口。截图检查覆盖窗口创建与绘制，真实宿主的焦点切换、选区和光标定位仍需在已启用的输入源中验证。
- 在「设置 → 辅助码」中开启全拼辅助码、双拼末尾辅助码或双拼直接辅助码后，可按组开启「翻页触发辅助码」。对应翻页方式也需要在「快捷键」中开启。用全拼自然码试打时，输入 `ni`、按 `=` 翻页，再输入 `re` 可筛出“你”。连续退格两次会恢复原页和高亮。五组开关默认关闭。
- 五笔提供 86、98 和新世纪三个版本。五笔拼音混输可开启五笔编码提示。词库页跟随当前五笔版本，三版的用户词条、权重和导出文件分开保存。离线构建从 `msime-dictionary` 的 `dict-v2.1.19` 提取 98 与新世纪码表。启动时在一个 SQLite 事务中补齐缺少的表，保留已有码表。
- 日语候选按假名读音独立调频，默认一次置前。在「设置 → 词库 → 日语词库」中可用罗马字、平假名或片假名查询和编辑词条。批量导入每行按 Tab 分隔词语、读音和可选权重，例如 `東京`、`とうきょう`、`10000`。导出只包含手动添加的词条。
- 注音使用 `msime-zhuyin.db`，标准键位下 `su3cl3` 可选“你好”。词库页支持导入 Rime、LibIME 文本和二进制格式。
- 在语音输入页选择「macOS 设备端」后，录音只交给系统设备端识别，跳过在线润色。首次使用需要语音识别和麦克风权限。语言选「自动」时跟随系统地区设置。系统缺少对应资源时不会切换到云端。录音开始时固定当次服务商。
- Windows 版的 sherpa-onnx 本地模型下载与流式识别、DR Dict macOS 主程序与现有兼容层的 Win32 原生命名迁移仍未完成（输入法侧的查词协议、快捷键、停靠与配置已接入，DR Dict 引擎/CLI 已可在 macOS 编译）；自动更新下载与安装已接入「关于」页。明确不做的 Windows 专有机制见 [docs/AGENTS.md](docs/AGENTS.md)，实现记录见 [移植日志](docs/porting-log.md)。
