# msime-macos 移植约定

本仓是 [msime-windows](https://github.com/metasequoiaime/msime-windows)（下称「参考实现」）在 macOS 上的 C++ 复刻。目标是**功能、行为和界面细节与参考实现对齐**，一切以性能为先。另一个参考是 [msime](https://github.com/metasequoiaime/msime)（Rust + Swift 的跨平台版本，其 `platforms/macos` 可以参考 IMK 的接入细节，但不复用它的代码）。开发时建议把两者检出到本仓同级的 `../Ref/` 目录下，部分测试会按这个相对路径查找参考实现的示例文件。

## 总原则

1. **能原样搬就原样搬。** 平台无关的逻辑（候选策略、配置读写、状态机、布局计算、皮肤解析……）从参考实现复制过来后尽量不改一行；需要改的只有真正碰到 Win32 / COM / Direct2D 的地方。改动处保持参考实现的命名、注释密度和代码风格。
2. **平台代码按 macOS 重写，不做大而全的模拟。** `platform/winshim/` 只提供类型、常量和语义能精确对上的少量函数（见下文）。窗口、命名管道、注册表、TSF、DPAPI 这类东西在调用点按 macOS 重写。
3. **必须用 C++。** AppKit / InputMethodKit 只有 Objective-C 接口，只允许用很薄的 `.mm` 胶水层（ObjC++）接入，业务逻辑全部在 C++ 里。不用 Swift。
4. **性能优先。** 不引入脚本引擎、WebView、额外进程间序列化；能在进程内直接调用的绝不走 IPC。唯一例外是独立的「水杉词典（DR Dict）」窗口：其界面沿用上游 Web 前端，用 C++ + WKWebView 承载（见 `docs/AGENTS.md`）。

## 进程模型

| 参考实现 | macOS |
|---|---|
| TSF DLL（注入每个宿主进程） | IMK 输入控制器 `macos/src/`（运行在输入法进程主线程） |
| MetasequoiaImeServer.exe（独立进程，命名管道） | 同一个输入法进程内，`server/src/` 的逻辑，**不再有管道** |
| Server 的 Main pipe 监听线程 | 「server 线程」：一个串行工作线程，按 FIFO 执行原来管道监听线程上的帧处理 |
| Server 的 worker 线程（任务队列） | 原样保留 |
| Server 的 UI 线程（Win32 消息循环） | AppKit 主线程（和 IMK 控制器同一个线程） |
| `PostMessage(hwnd, WM_xxx)` 投递到 UI 线程 | `msime::mac::PostToMainThread(std::function<void()>)`（`dispatch_async` 到主队列） |
| 设置窗口 MetasequoiaImeSettings.exe | 独立 app `水杉输入法.app`（内嵌在输入法 bundle 的 `Contents/Helpers` 里，可执行文件仍为 `MetasequoiaImeSettings`） |
| 表情面板 / 手写板 / 屏幕键盘（独立 exe） | 输入法进程内的非激活 NSPanel，直接通过当前 IMK client 上屏 |
| Watchdog | 不需要：IMK 进程由系统按需拉起 |
| Aux pipe（设置进程 → Server 的文本通知） | `CFMessagePort`，名字见 `platform/mac/aux_channel.h` |

**按键链路**（对应参考实现 windows/AGENTS.md 的「核心输入链路」）：

```text
IMK handleEvent:client:（主线程）
  → 本地影子状态同步判断是否吃键（对应 OnTestKeyDown / _IsKeyEaten）
  → InprocTransport::PostMain 投递到 server 线程，handleEvent 立即返回
  → server 线程执行原 event_listener 的帧处理，回复经 SendToTsfClientViaNamedpipe 的进程内实现
  → PostToMainThread 回到主线程，交给该 client 的 ClientSink::OnReply
  → 控制器调用 [client setMarkedText:…] / [client insertText:…]，候选窗由主线程绘制
```

server 线程处理选词时会等待主线程「已绘制」的回声（`Global::rendered_candidate_page_generation`），所以**主线程绝不能同步等待 server 线程**，否则会互相卡住到超时。

进程内传输接口固定在 `server/src/ipc/inproc_transport.h`，两侧都只依赖这个头。

## 文本与字符

- macOS 的 `wchar_t` 是 32 位，`std::wstring` 装的是完整 Unicode 码点（UTF-32），**不是** UTF-16。参考实现里按 UTF-16 码元计算的偏移（光标、预编辑长度、代理对判断）在这里自然变成按码点计算；与 NSString（UTF-16）交换时由 `platform/mac/string_convert.h` 统一换算，包括 UTF-16 偏移 ↔ 码点偏移。
- 不要用 `-fshort-wchar`：系统 libc 的宽字符函数是 32 位的，混用会出错。
- `FanyImeWireChar` 在非 Windows 下是 `char16_t`。进程内传输不使用固定长度的 wire 结构里的文本数组，文本一律用 `std::wstring` 传。

## 坐标与 DPI

- 进程内统一使用**左上角为原点、Y 向下的全局屏幕坐标，单位是 point**（主屏左上角为 (0,0)）。这样参考实现里所有按 Y 向下写的定位、避让、贴边逻辑可以原样保留。只有在和 AppKit 交接的地方（取光标矩形、设置窗口 frame）才翻转：`y_top_left = NSMaxY(primaryScreen.frame) - y_cocoa`，封装在 `platform/mac/screen_coords.h`。
- 参考实现里的「物理像素」在这里就是 point，DPI 一律按 96 处理（`GetDpi()` 返回 96 × 0 缩放，即 1 point = 1 DIP）。Retina 的 2x/3x 由 CoreGraphics 的 backing scale 处理，业务代码看不到。参考实现 server/AGENTS.md 里关于 DPI 的规则仍然成立：所有尺寸都是逻辑单位。

## 目录与归属

```
engine/        输入引擎（已移植，29 个测试全过）。只为 macOS 改平台分支。
vendor/        opencc、cpp-pinyin（第三方，不改）
third_party/   header-only 依赖：fmt、spdlog、toml++、nlohmann-json
platform/winshim/  Win32 头替身（windows.h 等）。只给本仓自己的目标用
platform/mac/      macOS 平台工具（ObjC++ 实现、C++ 接口）
ui/            msimeui：参考实现 ui/ 的 macOS 版，绘图层在 CoreGraphics/CoreText/ImageIO 上（ui/include/msimeui/apple/）
server/src/    参考实现 server/src 的移植，目录结构保持一致
server/tests/  参考实现 server/tests 中可移植部分
macos/         IMK 前端（参考实现 windows/src 的对应物）+ 输入法 app 入口、Info.plist、bundle 组装
resources/     出厂配置模板等
skins/         皮肤合集（原样）
scripts/       构建、安装、打包脚本
```

每个模块有自己的 CMake 文件，顶层 `CMakeLists.txt` 只负责 `add_subdirectory` / `include`：

| 文件 | 目标 |
|---|---|
| `platform/CMakeLists.txt` | `msime_winshim`（INTERFACE，winshim 头目录）、`msime_platform`（静态库） |
| `ui/CMakeLists.txt` | `msimeui`（静态库）、demo |
| `server/CMakeLists.txt` | 只 include 下面这些存在的片段 |
| `server/cmake/core.cmake` | `msime_server_core`：config、utils、log、conversion、english、mixed、session、cloud、ai、clipboard、statistics、skin、settings 下的非界面模块 |
| `server/cmake/ipc.cmake` | `msime_server_ipc`：ipc/、global/、defines/、进程内传输 |
| `server/cmake/voice.cmake` | `msime_voice`：voice-input/ 与 engine/voice 的 macOS 部分 |
| `server/cmake/window.cmake` | `msime_server_window`：window/（候选窗、悬浮工具栏、托盘菜单、光标状态提示） |
| `server/cmake/panels.cmake` | 表情面板、手写板、屏幕键盘 |
| `server/cmake/settings.cmake` | `MetasequoiaImeSettings.app` |
| `macos/CMakeLists.txt` | `MetasequoiaIME.app`（IMK 前端 + 链接以上全部） |

**多人并行时**：每人只改自己负责的目录和 CMake 片段；需要别的模块配合的改动，写进 `docs/porting-log.md` 自己那一节（只追加），不要直接改别人的文件。公共头文件的签名尽量保持和参考实现一致；必须改签名时（比如去掉 `HWND` 参数）在 porting-log 里写清楚。每人用自己的构建目录 `build-<模块名>`，避免 ninja 锁冲突。

## 命名：全仓 Mac 风格

用户要求：除了业务逻辑里本来就有的名字，本仓**不出现 Windows / Win32 风格的名字**（类型、句柄、常量、头文件名）。下面的 winshim 是第一阶段的过渡层，第一阶段收尾时做一次全仓机械改名（`scripts/mac-naming-rename.py`），此后 winshim 目录与 `windows.h` 不再存在，第二阶段从参考实现复制的代码也先过这个脚本。在此之前新写的代码不要再新增 Win32 名字的替身，能直接写成 macOS 原生实现的就直接写。

改名规则（脚本按此实现，最终表格以脚本为准）：

| Win32 | Mac 风格 |
|---|---|
| `<windows.h>`、`<Windows.h>` | `"platform/mac/MacTypes+Compat.h"` 一类的本仓头（名字随脚本定） |
| `BYTE/WORD/DWORD/UINT/INT/LONG/ULONG/DWORD64/UINT_PTR/LONG_PTR/SIZE_T` 等 | `std::uint8_t/std::uint16_t/std::uint32_t/unsigned/int/std::int32_t/…/std::uintptr_t/std::intptr_t/std::size_t` |
| `BOOL/TRUE/FALSE` | `bool/true/false` |
| `WCHAR/LPCWSTR/LPWSTR/PWSTR` | `wchar_t/const wchar_t */wchar_t *` |
| `HWND` | `NativeWindowRef`（不透明的 NSWindow 引用） |
| `POINT/SIZE/RECT` | `ScreenPoint/ScreenSize/ScreenRect`（整数，字段名不变：`x/y`、`cx/cy`、`left/top/right/bottom`） |
| `WPARAM/LPARAM/LRESULT` | `EventParam/EventLParam/EventResult`（msimeui 事件参数） |
| `HCURSOR` / `IDC_*` | `CursorKind` 枚举（映射到 NSCursor） |
| `HRESULT/S_OK/S_FALSE/E_*`、`SUCCEEDED/FAILED` | `OSStatus/noErr/kMsimeStatusFalse/kMsimeErr*`、`MSIME_SUCCEEDED/MSIME_FAILED`（负数为失败，语义同 HRESULT） |
| `VK_*` | `kKey*`（`KeyCode::kKeyReturn` 等；**数值保持参考实现的逻辑键值**，不是 Carbon `kVK_*`，前端入口负责把 `kVK_*` 翻译过来） |
| `WM_*`、`MK_*` | msimeui 事件枚举 / `kMouseButton*` 标志 |
| `MAX_PATH`、`ARRAYSIZE`、`LOWORD/HIWORD` 等宏 | 标准 C++ 写法（`std::size(...)`、位运算） |

`FanyIme*` 协议结构、`event_listener` 等业务命名属于参考实现的业务逻辑，**不改**。

## winshim 的边界（第一阶段过渡）

`platform/winshim/windows.h` 按文件拆分：

- `msime_win_types.h`：基础类型、句柄、`POINT/RECT/SIZE`、`HRESULT`、`VK_*`（数值与 Win32 一致）。
- `msime_win_ui.h`：ui 需要的窗口消息常量、光标、`GetKeyState` 等（由 ui 负责人维护）。
- `msime_win_sys.h`：server 逻辑需要的系统函数（由 server-core 负责人维护）。

只有当语义能**精确**对上时才在 winshim 里实现一个 Win32 函数（例如 `MultiByteToWideChar(CP_UTF8, …)`、`GetTickCount64`、`Sleep`）。语义对不上的（注册表、命名管道、`SendInput`、`CreateProcess`、DPAPI……）在调用点改写成 macOS 实现，并保留参考实现的注释说明原意。

图形层例外（方案 A）：为了让 msimeui 与各个 presenter 的绘制和排版代码可以逐行对照参考实现搬过来、细节完全对齐，`ui/include/msimeui/apple/` 提供一套**接口形状、方法名与参考实现所用的 2D 绘图/排版/图片解码接口一致**、但**名字全部是 Apple 图形栈**的 C++ 接口，底层真正由 CoreGraphics（Quartz 2D）、CoreText、ImageIO 实现：

| 头文件 | 底层 | 类型命名 |
|---|---|---|
| `QuartzGraphics.h` | CoreGraphics | `QuartzRenderTarget`、`QuartzSolidColorBrush`、`QuartzPathGeometry`、`QUARTZ_COLOR_F`、`Quartz::ColorF` … |
| `CoreTextLayout.h` | CoreText | `CoreTextFactory`、`CoreTextFormat`、`CoreTextLayout`、`CORETEXT_FONT_WEIGHT_NORMAL` … |
| `ImageIODecoding.h` | ImageIO | `ImageIOImagingFactory`、`ImageIOBitmapDecoder` … |
| `AppleRef.h` | 引用计数 | `msimeui::apple::AppleRef<T>` |

本仓任何地方都不出现 D2D / DWrite / WIC / WRL 的名字和头文件名。从参考实现复制过来的绘制代码先用 `scripts/apple-graphics-rename.py` 机械改名（`ID2D1Xxx`→`QuartzXxx`、`D2D1_`→`QUARTZ_`、`D2D1::`→`Quartz::`、`IDWriteXxx`→`CoreTextXxx`、`DWRITE_`→`CORETEXT_`、`IWICXxx`/`WICXxx`→`ImageIOXxx`、`ComPtr`→`AppleRef`，以及对应的 include），再处理剩下的平台差异。

## macOS 平台约定

- bundle id：输入法 `com.metasequoiaime.inputmethod.MetasequoiaIME`，输入源 id 前缀同上（`.Chinese` 等），设置 app `com.metasequoiaime.MetasequoiaImeSettings`。显示名「水杉输入法」。
- 安装位置：`~/Library/Input Methods/MetasequoiaIME.app`。
- 数据目录：引擎的 `data_directory()`，即 `~/Library/Application Support/metasequoiaime`（可被 `METASEQUOIA_IME_DATA_DIR` 覆盖），词库 `msime.db`、`english.db`、`others.db`、`dict_japanese.dat`、`helpcodes/` 都在这里。配置 `config.toml` 的位置与参考实现 `ime_paths` 的规则一致（数据目录下），`METASEQUOIA_IME_CONFIG_DIR` 覆盖。
- 仅支持 Apple Silicon（arm64），部署目标 macOS 13。
- 凭据保护（参考实现用 DPAPI）改用钥匙串或等价的本机加密，接口保持 `credential_protection.h`。
- 网络用 libcurl（系统自带）。SQLite 用系统库。zlib 用系统库。
- 日志用 spdlog，写到 `~/Library/Logs/MetasequoiaIME/`。
- 不链接 Homebrew 的 dylib（发布包里不存在）。Boost 只用头文件（需要 Boost.JSON 时用 header-only 的 `boost/json/src.hpp` 方式）。

## 验证

- 引擎：`ctest --test-dir build -R <名字>`，需要 `METASEQUOIA_IME_DATA_DIR="$HOME/Library/Application Support/metasequoiaime"`（本机这里已有词库）。
- 每个模块移植完要能编译通过，并把参考实现里对应的可移植单测一起搬过来跑通。
- 改了界面的，要真正把窗口画出来截图核对（`screencapture -l <windowid>` 或在代码里把 view 渲染成 PNG）。
