# 移植日志

各模块负责人只在自己那一节追加：对外接口的变化、需要别的模块配合的事项、与参考实现的已知差异。

## engine

- 已移植，`ctest` 29/29 通过（数据目录 `~/Library/Application Support/metasequoiaime`）。
- `ngram/octagram/octagram_gram.cpp`：Win32 文件映射改为 POSIX `mmap`。
- `ngram/CMakeLists.txt`：libc++ 下用 `_LIBCPP_ENABLE_CXX17_REMOVED_UNARY_BINARY_FUNCTION` 编 kenlm。
- `neural/rescore_worker.cpp`：后台打分线程在 macOS 上设为 `QOS_CLASS_UTILITY`（对应 Windows 的 BELOW_NORMAL）。

## platform

- third_party：nlohmann-json 原先是指向 Homebrew Cellar 的断链，已换成真实头文件拷贝；fmt 确认是实体目录。
- 已知：`Boost::headers` 的 include 目录是 `/opt/homebrew/include`，会顺带暴露 Homebrew 的其他头文件。third_party 的头因为排在前面（SYSTEM INTERFACE 先链接）而优先；发布前把用到的 Boost 头裁剪进 third_party 以去掉这条路径。

- （server-core）`platform/mac/` 新增，全部 C++ 接口、`msime::mac` 命名空间（Mac 风格命名），源文件列在 `platform/sources.cmake`，系统框架经 `cmake_language(DEFER)` 挂到 `msime_platform`：
  - `app_paths.h`：`ExecutablePath()`、`ExecutableDirectory()`、`EnclosingAppBundle()`、`ResourceDirectory()`（.app 里是 `Contents/Resources`，否则是可执行文件目录）、`HomeDirectory()`、`UserLogsDirectory()`（`~/Library/Logs/MetasequoiaIME`）、`TemporaryDirectory()`。
  - `aux_channel.h`：`AuxPortName()`、`StartAuxListener(AuxMessageHandler)`、`StopAuxListener()`、`IsAuxListenerRunning()`、`SendAuxMessage(const std::wstring &, double timeout_seconds = 0.2) -> bool`、`SendAuxMessageViaPort(...)`。CFMessagePort `com.metasequoiaime.inputmethod.MetasequoiaIME.aux`（`METASEQUOIA_IME_AUX_PORT_NAME` 可改），UTF-8 文本；回调在主线程；发送方就是监听方进程时直接投递，不走端口。
  - `crypto.h`（`msime::mac::crypto`）：`Md5/Sha1/Sha256/HmacSha1/HmacSha256`、`Sha256Stream`、`RandomBytes`、`ToHex`、`Base64Encode/Base64Decode`（严格，拒收非规范编码）、`Aes256CbcEncrypt/Decrypt`、`ConstantTimeEqual`。
  - `keychain.h`（`msime::mac::keychain`）：`Read/Write/Remove/GetOrCreateRandomKey(service, account, size, trusted_app_paths)`、`SetUserInteractionAllowed(bool)`；`METASEQUOIA_IME_KEYCHAIN_PATH` 指向私有钥匙串文件时只在那里读写（测试用）。
  - `named_lock.h`：`NamedMutexLock(name, timeout_ms)`（同线程可重入、跨线程 / 跨进程互斥：进程内条件变量 + `$TMPDIR/com.metasequoiaime.<name>.lock` 上的 `flock`），`SingleInstanceLock(name)`、`NamedLockFilePath(name)`。
  - `pasteboard.h`（`msime::mac::pasteboard`）：`ChangeCount()`、`IsConcealedOrTransient()`、`ReadString()`、`WriteString()`。
  - `system_settings.h`：`IsSystemAppearanceLight()`（读 `AppleInterfaceStyle`，不需要 NSApp）、`SystemAnimationsEnabled()`（减弱动态效果）、`SystemProxySettings` + `ReadSystemProxySettings()`（`CFNetworkCopySystemProxySettings`）。
  - `input_source.h`（`msime::mac::input_source`，只在主线程调）：`kBundleId`、`SourcesForBundle()`、`RegisterBundle(path)`、`EnableAll()`、`SelectPrimary()`、`IsCurrentSourceFromBundle()`、`OpenKeyboardSettings()`、`DefaultInstalledBundlePath()`。
  - `workspace.h`（`msime::mac::workspace`）：`OpenUrl`、`OpenFile`、`RevealInFinder`、`LaunchApplication(app_path, args, activate)`、`RunningApplicationPids(bundle_id)`、`ActivateRunningApplication`、`TerminateRunningApplications`、`ApplicationPathForBundleId`、`PostDistributedNotification(name, payload)`、`AddDistributedObserver/RemoveDistributedObserver`（回调在主线程）。
  - `fonts.h`（`msime::mac::fonts`）：`SystemFontFamilies()`、`ResolveFamilyName(name)`、`LocalizedFamilyName(family)`、`MeasureTextWidth(text, family, size)`（CoreText CTLine）。
  - `file_dialog.h`：`PromptOpenFile(title, extensions)`（NSOpenPanel，主线程）。
  - `screen_coords.h` 追加（原 API 不变）：`AllScreenRects(bool work_area)`、`CursorPosition(x, y)`、`IsFrontmostApplicationFullscreen()`。
- （server-core）`platform/winshim/msime_win_sys.h` + `platform/mac/win_sys.cpp`：第一阶段过渡用的 Win32 名字替身，**全仓改名脚本要处理**：类型 `LSTATUS`、`NTSTATUS`、`SYSTEMTIME`、`FILETIME`（`LPSYSTEMTIME`、`LPFILETIME`）；函数 `GetLastError`、`SetLastError`（线程局部）、`GetLocalTime`、`GetSystemTime`、`GetSystemTimeAsFileTime`、`GetTickCount64`、`GetTickCount`、`Sleep`、`GetCurrentProcessId`、`GetCurrentThreadId`、`MultiByteToWideChar`、`WideCharToMultiByte`（CP_ACP/CP_OEMCP 按 UTF-8）、`lstrlenW`、`SecureZeroMemory`、`MoveFileExW`、`DeleteFileW`（另有吃 `const char *` UTF-8 路径的重载，给 `path::c_str()` 用）；宏 `ZeroMemory`、`CopyMemory`、`MoveMemory`、`FillMemory`、`INFINITE`、`WM_USER`、`WM_APP`、`CP_ACP/CP_OEMCP/CP_UTF8`、`MB_ERR_INVALID_CHARS`、`WC_ERR_INVALID_CHARS`、`MOVEFILE_REPLACE_EXISTING/COPY_ALLOWED/WRITE_THROUGH`、`ERROR_SUCCESS/NO_ERROR/ERROR_INVALID_FUNCTION/FILE_NOT_FOUND/PATH_NOT_FOUND/ACCESS_DENIED/INVALID_HANDLE/NOT_ENOUGH_MEMORY/NOT_SAME_DEVICE/SHARING_VIOLATION/LOCK_VIOLATION/FILE_EXISTS/INVALID_PARAMETER/INSUFFICIENT_BUFFER/DIR_NOT_EMPTY/ALREADY_EXISTS/NO_UNICODE_TRANSLATION/TIMEOUT`。测试专用的替身另在 `server/tests/mac/core/win_test_compat.h`（`GetEnvironmentVariableW`、`SetEnvironmentVariableW`、`_wputenv_s`、`_wdupenv_s`、`GetACP`、`CreateFileW`、`CloseHandle`、`GetFileAttributesW`、`SetFileAttributesW` 与相关常量）和 `server/tests/mac/core/include/winsock2.h`（`SOCKET`、`WSAStartup`、`closesocket`、`getsockname(int*)` 等）。
- （server-core）注意 `wchar_t` 是 UTF-32：`MultiByteToWideChar` 返回的是码点数。按 UTF-16 码元定义的上限（IPC 线格式）要显式用 `msime::text::Utf8ToUtf16(...).size()` 数，`settings/dictionary_validation.cpp` 的 `QuickPhraseFitsNamedPipe` 与 `config/ime_config_fonts.cpp` 的 32 字上限已改。

## ui

- 已移植，`msimeui` 静态库与 4 个 demo（`msimeui-demo`、`msimeui-emoji-panel`、`msimeui-handwriting-demo`、`msimeui-keyboard-demo`，均为 `.app`）编译通过；`ctest -R msimeui`（`msimeui-tests`，参考实现 ui/tests 全部 16 个文件、109 个用例）全过。构建：`cmake -S . -B build-ui -G Ninja && ninja -C build-ui msimeui msimeui-demo msimeui-tests`。
- 目录：`ui/include/msimeui/apple/`（公开的 Apple 图形层头文件）、`ui/src/apple/`（CoreGraphics / CoreText / ImageIO 实现）、`ui/src/mac/`（AppKit 宿主窗口、NSTextInputClient、Application）。控件、布局、渲染代码与参考实现逐行对应，只改了平台调用点。
- **图形层改名（方案 A）**：接口形状、方法名与参考实现一致，名字全部换成 Apple 图形栈。从参考实现复制绘制代码先跑 `scripts/apple-graphics-rename.py <文件>...`（幂等；`--check` 只报告），映射表见 `ui/include/msimeui/apple/README.md`：

  | 参考实现 | msimeui/apple |
  |---|---|
  | `<d2d1*.h>`、`<d2d1helper.h>`、`<d2d1effects.h>`、`<d2d1svg.h>`、`<dcommon.h>` | `"msimeui/apple/QuartzGraphics.h"` |
  | `<dwrite*.h>` | `"msimeui/apple/CoreTextLayout.h"` |
  | `<wincodec.h>` | `"msimeui/apple/ImageIODecoding.h"` |
  | `<wrl/client.h>`、`<shlwapi.h>`、`<objbase.h>`、`<unknwn.h>`、`<propidl.h>` | `"msimeui/apple/AppleRef.h"` |
  | `<d3d11.h>`、`<dcomp.h>`、`<dxgi*.h>` | 删除 |
  | `ID2D1Xxx` / `D2D1_XXX`、`D2D_XXX` / `D2D1::` / `D2DERR_`、`DXGI_ERROR_` / `DXGI_FORMAT_` | `QuartzXxx` / `QUARTZ_XXX` / `Quartz::` / `QUARTZERR_` / `QUARTZ_FORMAT_` |
  | `D2D1CreateFactory`、`CLSID_D2D1Xxx` | `QuartzCreateFactory`、`CLSID_QuartzXxx` |
  | `IDWriteTextXxx`、`IDWriteXxx` / `DWRITE_XXX` / `DWriteCreateFactory` | `CoreTextXxx`（`CoreTextFormat`、`CoreTextLayout`…）/ `CORETEXT_XXX` / `CoreTextCreateFactory` |
  | `IWICXxx`、`WICXxx` / `GUID_WICPixelFormatXxx` / `GUID_ContainerFormatXxx` / `CLSID_WICImagingFactory*` / `WINCODEC_ERR_` | `ImageIOXxx` / `ImageIOPixelFormatXxx` / `ImageIOContainerFormatXxx` / `CLSID_ImageIOImagingFactory` / `IMAGEIO_ERR_` |
  | `Microsoft::WRL::ComPtr`、`ComPtr` | `msimeui::apple::AppleRef`、`AppleRef` |
  | 方法 `DeviceResources::GetDWriteFactory`、`CreateBitmapFromWicBitmap` | `GetCoreTextFactory`、`CreateBitmapFromImageIOBitmap` |

- **已实现的图形接口**（真实实现，非桩）：
  - Quartz：工厂（矩形 / 圆角矩形 / 椭圆 / 路径几何、笔触样式、窗口渲染目标）；渲染目标 = 设备上下文 5（`FillRectangle`、`DrawRectangle`、`Fill/DrawRoundedRectangle`、`Fill/DrawEllipse`、`DrawLine`、`Fill/DrawGeometry`、`FillOpacityMask`、`DrawBitmap`（含源矩形、插值、不透明度）、`DrawText`、`DrawTextLayout`、`DrawImage`、`DrawSvgDocument`、`Push/PopAxisAlignedClip`（含 ALIASED 像素对齐）、`Push/PopLayer`（内容边界、几何遮罩 + 遮罩变换、不透明度）、`Set/GetTransform`、`Clear`、`Begin/EndDraw`、`Set/GetDpi`、`Set/GetAntialiasMode`、`Set/GetTextAntialiasMode`、`SetTarget/GetTarget`、`CreateSolidColorBrush`、`CreateBitmapBrush`、`CreateImageBrush`（WRAP/CLAMP 平铺）、`CreateLayer`、`CreateBitmap`、`CreateBitmapFromImageIOBitmap`、`CreateCompatibleRenderTarget`、`CreateEffect`、`CreateSvgDocument`）；位图（`Map/Unmap`、`CopyFromBitmap/Memory/RenderTarget`）；路径 sink（直线、三次 / 二次贝塞尔、椭圆弧、空心 / 闭合图形、填充规则）；`GetBounds`、`Fill/StrokeContainsPoint`、`CombineWithGeometry`、`Outline`、`Simplify`、`Widen`；高斯模糊效果（三次盒式模糊逼近，soft 边界）；SVG 文档（svg/g/path/rect/circle/ellipse/line/polyline/polygon/use/defs/symbol/clipPath，样式继承、`currentColor`、transform、viewBox / preserveAspectRatio）。
  - CoreText：工厂 2（文本格式、布局、省略号、字体回退构建器、系统回退）、字体集合 / 族 / 字体（`FindFamilyName`、`GetFirstMatchingFont`、`GetMetrics`、`HasCharacter`）、文本格式 1（对齐、段落对齐、换行、截断、行距、回退）、文本布局 1（按范围的字族 / 字重 / 字形 / 字号 / 下划线 / 删除线 / drawing effect / 内联对象 / 字距 / 区域，`GetMetrics`、`GetLineMetrics`、`GetOverhangMetrics`、`GetClusterMetrics`、`DetermineMinWidth`、`HitTestPoint`、`HitTestTextPosition`、`HitTestTextRange`），彩色表情。
  - ImageIO：解码（PNG/JPEG/GIF/BMP/WebP/HEIC/TIFF/ICO；GIF 自己解析，帧是原始帧矩形 + WIC 同名元数据），格式转换、缩放、裁剪、内存位图、流、PNG/JPEG 编码。`AnimatedImage` 的 APNG 解析原样保留。
- **与参考实现的差异（使用方须知）**：
  - 字体映射：Noto Sans SC / Microsoft YaHei / DengXian / SimSun → PingFang SC，Segoe UI → 系统字体，Consolas → Menlo，Segoe UI Emoji → Apple Color Emoji（装了同名字体就用原字体）。`FindFamilyName` 对这些名字报告存在。行高按 macOS 字体的 ascent/descent/leading 计算（lineGap 放在行底），所以和 Windows 的行高差零点几个 DIP。
  - 图标字体 "Segoe Fluent Icons" / "Segoe MDL2 Assets" 是虚拟字体：约 50 个常用码位（E713 设置、E76E 表情、E765 键盘、E721 搜索、E894/E8BB 关闭、E921–E923 标题栏、E77F 粘贴、F6B8/F4AA/F4A9/ED59/F6BA 表情面板页签……）用 SF Symbols 画；输入法专用码位（E982 中、E983 英、EC46 半、F138 全、F110/F111 标点、E88C/E88D 繁简）报告缺字，`ResolveIconGlyph` 因此返回 `family == nullptr`，调用方按参考实现退回文字标签。
  - 窗口渲染目标的 DPI = 96 × backing scale（Retina 上 192）；`msimeui::Window::GetDpi()` 仍是 96，DIP = point。按渲染目标 DPI 做像素对齐的代码（`Snap`、`PixelSnapper`、`NativeSizeSnapOffset`）对齐到物理像素。`SetDpiOverride(dpi)` 按 dpi/96 缩放。
  - 窗口渲染目标只在宿主窗口的 `WM_PAINT`（`drawRect:`）里真正出图；其余时间的绘制被丢弃。没有 DirectComposition：`EnsureForComposition` 与 `EnsureForWindow` 是同一条路径，`Present` 什么也不做；`SetBackdrop` 是内容视图下面的 `NSVisualEffectView`（深色染色用 HUD 材质，否则 Popover 材质），不做染色 / 亮度混合。
  - 文字抗锯齿只有开 / 关（无 ClearType）。效果只有高斯模糊。`CombineWithGeometry` 在 macOS 13 上 EXCLUDE/XOR 用奇偶填充近似。`CoreTextLayout::Draw`（自定义渲染器）返回 E_NOTIMPL；内联对象只占位。首字符的 leading 字距、minAdvance 不生效；不支持双向文本。
  - 文本位置、长度按 `wchar_t`（码点）计。
  - 所有 IID 由接口名散列得到，只在进程内有效；`CoCreateInstance` 只认 `CLSID_ImageIOImagingFactory`。
- **宿主窗口（HWND）**：`HWND` 是不透明句柄，指向 msimeui 的宿主窗口（NSWindow / NSPanel + 自绘 layer-backed NSView），见 `ui/include/msimeui/mac/HostWindow.h`。`msimeui::mac::CreateHostWindow(exStyle, title, style, x, y, w, h, owner, WNDPROC, param)` 对应 `CreateWindowExW`：视图把 AppKit 事件翻译成 Win32 消息交给窗口过程（`WM_NCCREATE`（`CREATESTRUCTW`）/ `WM_CREATE` / `WM_SIZE` / `WM_MOVE` / `WM_PAINT` / `WM_MOUSEMOVE` / `WM_L|R|MBUTTONDOWN|UP|DBLCLK` / `WM_MOUSEWHEEL`（屏幕坐标）/ `WM_MOUSELEAVE` / `WM_SETCURSOR` / `WM_NCHITTEST`（返回 `HTCAPTION` 时拖动窗口）/ `WM_NCLBUTTONDOWN|UP` / `WM_KEYDOWN|UP` / `WM_CHAR` / `WM_SETFOCUS|KILLFOCUS` / `WM_ACTIVATE` / `WM_TIMER` / `WM_CLOSE` / `WM_DESTROY` / `WM_SHOWWINDOW` / `WM_CAPTURECHANGED`），坐标单位 point、左上原点。候选窗等宿主照参考实现的写法：自己建窗口、窗口过程里调 `Window::DispatchImportedMessage`，再 `AdoptExistingHwnd`。
  - 样式：`WS_CAPTION` → 带标题栏的 NSWindow；`WS_POPUP` → 无边框；`WS_EX_NOACTIVATE` / `WS_EX_TOOLWINDOW` → 非激活 NSPanel（不抢焦点、`hidesOnDeactivate = NO`、所有桌面空间可见，默认不能成为 key window：需要键盘的面板调 `SetHostCanBecomeKey(hwnd, true)`）；`WS_EX_TOPMOST` → 浮动层级（与 NOACTIVATE 一起时为弹出菜单层级）；`WS_EX_TRANSPARENT` → 鼠标穿透。另有 `SetHostIgnoresMouseEvents`、`SetHostCornerRadius`（代替 `DWMWCP_ROUND`）、`SetHostHasShadow`、`SetHostLevel`、`SetHostAlpha`、`SetHostBackdrop`、`SnapshotHostWindow`（把窗口内容渲染成 PNG，截图核对不需要屏幕录制权限）、`CopyTextToPasteboard` / `ReadPasteboardText`、`MacKeyCodeFromVirtualKey`、`RunMessageLoop`（独立 app 用；输入法进程里不要调）。
  - `platform/winshim/msime_win_ui.h`（本节维护）：窗口消息、`MK_*`、`WHEEL_DELTA`、`HT*`、`WS_*`、`SW_*`、`SWP_*`、`GWL*`、`IDC_*`、`SPI_*`、`LOGFONTW`、`CREATESTRUCTW`、`TRACKMOUSEEVENT`、`GUID`/`IID`、`InterlockedIncrement/Decrement`，以及只作用于宿主窗口的 `SetTimer`、`KillTimer`、`InvalidateRect`、`UpdateWindow`、`GetClientRect`、`GetWindowRect`、`ScreenToClient`、`ClientToScreen`、`GetCursorPos`、`ShowWindow`、`SetWindowPos`、`MoveWindow`、`IsWindow`、`IsWindowVisible`、`DestroyWindow`、`WindowFromPoint`、`DefWindowProcW`、`SendMessageW`、`PostMessageW`、`Get/SetWindowLongPtrW`（USERDATA/STYLE/EXSTYLE/WNDPROC）、`SetCapture`、`ReleaseCapture`、`GetCapture`、`SetFocus`、`GetFocus`、`TrackMouseEvent`、`PostQuitMessage`、`CreateRectRgn`、`SetWindowRgn`（矩形集合区域：绘制裁剪 + 区域外点击穿透）、`DeleteObject`，和 `GetKeyState`、`GetAsyncKeyState`、`LoadCursorW`、`SetCursor`、`GetDoubleClickTime`、`GetCaretBlinkTime`、`SystemParametersInfoW`（`SPI_GETWHEELSCROLLLINES` 恒为 3、`SPI_GETCLIENTAREAANIMATION` 跟随“减弱动态效果”、`SPI_GETWORKAREA`）。实现在 msimeui 里，用到它们的目标要链接 `msimeui`。
  - `GetKeyState`：派发一个 NSEvent 期间读这个事件的修饰键（Win32 语义：消息产生时的状态），否则读当前修饰键；**Command 键同时报告为 `VK_CONTROL`**，所以参考实现的 Ctrl+A/C/X/V/Z 在 macOS 上就是 Cmd+A/C/X/V/Z（真正的 Control 也算）；Control+单击按右键处理。
  - 滚轮：触控板的精确增量按 1 格（`WHEEL_DELTA`）= 100 point 折算，鼠标滚轮 1 行 = 1 格；方向随系统“自然滚动”设置。
  - 冲突提示：`msime_win_ui.h` 预定义了 `__COREFOUNDATION_CFPLUGINCOM__` 和 `IUNKNOWN_C_GUTS`，让 CoreFoundation 的 CFPlugInCOM.h（自带 HRESULT/REFIID/E_* 定义）整个跳过；同一翻译单元里 `windows.h` 必须先于 Apple 头文件。`msimeui` 也把这两个宏作为 PUBLIC 编译定义导出。ObjC++ 文件按 `ui/src/mac/WinPrelude.h` 的顺序包含（Win32 的 `BOOL` 是 int，objc 的是 bool）。`LARGE_INTEGER` 由 `AppleRef.h` 提供，保护宏 `MSIME_LARGE_INTEGER_DEFINED`。
  - `LONG` 是 `int32_t`：参考实现里 `max(x, 0L)` / `max(x, 1L)` 这种写法在 macOS 上编不过，改成 `LONG{0}`（msimeui 里已改）。
- **文本框输入法**：TSF 文本存储换成 `ui/src/tsf/TextStore.h` + `ui/src/mac/TextStore.cpp`（实现宿主视图的 NSTextInputClient 一侧）。获得焦点的 TextBox 把自己登记为窗口的输入目标；组合串（marked text）写进编辑器文本、按子句画细 / 粗下划线，`firstRectForCharacterRange` 按参考实现 `GetTextExt` 的算法给出候选窗位置；没有组合串时的普通键入仍按 `WM_KEYDOWN` + `WM_CHAR` 派发。剪贴板用 NSPasteboard。`Ctrl+Backspace/Delete` 的分词词表 `assets/dict.txt` 打进 app 的 `Resources/assets/`。
- 将来的全仓 Mac 风格改名：`HWND` 即 `NativeWindowRef`（宿主窗口句柄），`HCURSOR` 的值就是 `IDC_*` 编号（→ `CursorKind`），`WPARAM/LPARAM` 语义同 Win32（→ `EventParam/EventLParam`）。msimeui 本身没有引入新的 Win32 名字类型。
- demo：手写 demo 的识别器（参考实现是 Windows Ink）换成 Vision 的文字识别（把笔画画成图识别，效果不如专用手写识别）；键盘 demo 的 `SendInput` 换成 `CGEventPost`（需要辅助功能权限）；表情面板 demo 的剪贴板换成 NSPasteboard。
- 未完成 / 已知缺口：没有在真实的 IMK 宿主进程里验证非激活面板（候选窗）的焦点行为；`SetBackdrop` 的材质只近似；表情面板 / 手写 / 键盘 demo 只验证了能编译启动，没有逐项截图核对；性能只在 Debug 构建下粗看过（Release 下未测帧率）。

## server-core

### 构建

- `server/cmake/core.cmake`：`msime_server_common`（INTERFACE：server 的 include 路径、`FANY_DEBUG`、winshim、platform、引擎、Boost 头、fmt/spdlog/toml++/nlohmann；`-Wno-nonportable-include-path`）与静态库 `msime_server_core`（按参考实现用 **C++17** 编，`path::u8string()` 等行为原样）。另有命令行工具 `MetasequoiaImeDictionaryReplay`、`MetasequoiaImeDictionaryBuild`（输出到 `build/bin`，`main` 把 UTF-8 参数转宽后调原样保留的 `wmain`）。
- vendor：`vendor/opencc`（静态库 + 构建期用 opencc_dict / Python 生成 .ocd2，与参考实现同一张 `MSIME_OPENCC_RUNTIME_FILES` 清单）、`vendor/cpp-pinyin`（静态库 + `res/dict`）。目标 `msime_server_runtime_assets` 把它们拷到 `${CMAKE_BINARY_DIR}/bin/assets/opencc` 与 `bin/dict`。**macos/ 组装 bundle 时**用缓存变量 `MSIME_OPENCC_RUNTIME_FILES`、`MSIME_CPP_PINYIN_DICT_DIR` 拷进 `Contents/Resources/assets/opencc` 与 `Contents/Resources/dict`（运行时按 `msime::mac::ResourceDirectory()` 找）。
- `engine/voice`（`MetasequoiaIme::Voice`）在 core.cmake 里按与 voice.cmake 相同的写法加入（谁先 include 谁加），`msime_server_core` PUBLIC 链接它（`settings/api_credential_test_request.h` 用其润色协议）。
- `msime_server_core` 依赖但不包含 `voice-input/voice_providers.cpp`（`VoiceInput::*`，在 msime_voice 里）：最终链接时要同时链 msime_voice。
- Boost.JSON：header-only，`utils/boost_json_src.cpp` 是全产品**唯一**包含 `boost/json/src.hpp` 的翻译单元，链接 msime_server_core 的目标都从这里拿符号，别的模块不要再包含它。
- third_party 只有 `toml.hpp`，core.cmake 在 `build/generated/toml++/toml.h` 生成转发头，参考实现的 `#include <toml++/toml.h>` 不用改。
- `msime_version.h` 的版本取顶层 `project()` 版本（0.9.0），可用 `MSIME_PRODUCT_VERSION_OVERRIDE` 覆盖；出厂皮肤清单 `builtin_skin_manifests.inc` 照参考实现生成。

### 各模块状态（全部编进 msime_server_core 并通过编译）

- **config**：逻辑原样。`ConfigFileLock` → `msime::mac::NamedMutexLock("MetasequoiaIme.ConfigFile", 5000)`（输入法与设置 app 共用）。只读属性 → 属主写权限。系统深浅色 → `AppleInterfaceStyle`。字体枚举 / 解析 → CoreText（返回 CoreText 能回认的规范族名，如 "PingFang SC"）。`ime_config_write.cpp` 的通知改写见下「对外接口」。`MergeConfigIntoTemplate`、300ms 轮询所依赖的 `ReloadImeConfigIfChanged` 原样（轮询定时器本身在 window 模块的 `TIMER_ID_CONFIG_SYNC`，由 window 负责人在主线程上按 300ms 重建）。ACP 乱码恢复（`RecoverLegacyAcpMangledConfig`）在 macOS 上自然是空操作。
- **credential_protection**：DPAPI → AES-256-CBC + HMAC-SHA256，64 字节随机密钥放登录钥匙串（service `com.metasequoiaime.credential-protection`，account `config.credential.v1`），前缀 `keychain:`。`dpapi:` 值仍算已加密但解不开（返回 nullopt，当作没填）。钥匙串项的访问控制列表里放了当前程序与另一个 app（输入法 bundle 的 `Contents/Applications/MetasequoiaImeSettings.app` / 设置 app 的宿主 bundle）。**已知风险**：访问控制按代码签名认程序，ad-hoc 签名的开发构建每次重编后第一次读会弹授权框；正式发布须用固定的 Developer ID 签名。输入法进程不希望阻塞时可调 `keychain::SetUserInteractionAllowed(false)`。
- **utils**：`ime_paths` 规则与引擎 `data_directory()` 一致（`METASEQUOIA_IME_DATA_DIR` → `~/Library/Application Support/metasequoiaime`；`METASEQUOIA_IME_CONFIG_DIR` 只改配置目录）；注册表 DataDir 一项不适用（macOS 没有安装器选数据目录）；ACL / 完整性标签 → 「目录存在、属主可写」。`common_utils` 的 Boost.Locale 转换换成 `platform/mac/string_convert.h`；`SendImeInputs`（SendInput，参考实现里也无人调用）已移除；`ShowErrorMessage` → `CFUserNotificationDisplayAlert`。`network_proxy` 见下。新增 `utils/http_client.h`（libcurl，统一经 `NetworkProxy::ApplyToCurl`，支持流式接收、响应头、HEAD、低速超时），替换所有 WinHTTP 调用（云输入、更新清单、模型下载、搭配模型目录与探测）。`process_priority` → nice + Darwin 后台状态（`PRIO_DARWIN_BG`）；`thread_priority` → QoS（ABOVE_NORMAL+ = USER_INTERACTIVE、NORMAL = USER_INITIATED、BELOW_NORMAL = UTILITY、更低 = BACKGROUND，`THREAD_PRIORITY_*` 宏在 `thread_priority.h` 里给出）；`serial_task_runner` 低优先级 = QoS UTILITY；`single_instance.h` → `SingleInstanceLock`（flock）；`surface_theme_config` → 系统外观；`candidate_size_estimator` → CoreText 量宽（默认字体 PingFang SC）；`hanzi_pinyin` 的 cpp-pinyin 词典在 `ResourceDirectory()/dict`。
- **window_utils**（utils 下，但是窗口定位）：显示器 / 工作区 → `screen_coords.h`（左上原点 point），缩放恒为 1；`KeepRectOnVisibleScreens` 的「矩形是否被全部屏幕的并集覆盖」用矩形差集实现，交回的 `HMONITOR` 是「屏幕序号 + 1」，用新函数 `GetMonitorAreasFromHandle()` 换回区域；`ClipWindowToVisibleScreens` 是空操作（NSWindow 伸出屏幕的部分本就不显示）；`IsForegroundD3DExclusiveFullscreen` 恒 false；`CheckFullscreen(hwnd)` 忽略 hwnd，改判前台 app 最前面的普通层窗口是否铺满屏幕；`GetMonitorCoordinates()` 取鼠标所在屏；`GetTaskbarHeight()` 取 Dock 占的宽度。需要窗口矩形 / 拖动状态的函数通过新接口 `SetWindowUtilsHwndHooks({get_window_rect, is_in_move_size_loop})` 由 window 模块提供。
- **log**：`InitializeSpdLog()` 现在把 spdlog 默认 logger 换成 `~/Library/Logs/MetasequoiaIME/<进程名>.log`（4MB × 3 滚动）。诊断日志（`candidate_diag_log`）目录改为 `DiagnosticLogNaming::DefaultDirectory()` = `~/Library/Logs/MetasequoiaIME`，数据目录 `logs/` 降为后备；文件名规则不变（`swprintf` 在 C locale 下处理不了中文前缀，改为手工拼）。
- **conversion**：OpenCC 资源目录 = `ResourceDirectory()/assets/opencc`；系统所在地 / 区域格式 → `CFLocale`（`kCFLocaleCountryCode`、标识符转 BCP 47）。
- **english / mixed / ai / cloud**：逻辑原样。BCrypt 摘要 / HMAC / 随机数 / Base64 → `platform/mac/crypto.h`；`gmtime_s` → `gmtime_r`；`_getpid` → `getpid`。`ChatCompletions` 的「非 UTF-8 响应按 ANSI 代码页再解一次」在 macOS 上 ANSI = UTF-8，等于不转换（GBK 报错页会显示替换字符）。真实联网冒烟：`cloud_ime_network`（`MSIME_NETWORK_TESTS=1`）向 Google Input Tools 发 "nihao"，经本机系统代理拿到「你好」，已跑通一次。AI 服务商只做离线的请求构造 / 解析测试。
- **clipboard**：历史存储逻辑原样；具名互斥量 → `NamedMutexLock`。监视器：`AddClipboardFormatListener` 换成后台串行队列上每 500ms 看一次 `NSPasteboard.changeCount`，变化后照参考实现等 80ms 再读；带 nspasteboard.org 「隐藏 / 临时 / 自动生成」标记的内容（密码管理器）不进历史。
- **statistics**：store / aggregate / overview / frames / candidate capture 原样。管道监听换成进程内 API：`MsimeStats::SubmitStatsFrame(data, size)`（同样的线格式与全部校验，`source_process_id` 必须是本进程）与 `SubmitStatsEvents(events, dropped_count)`，在一条低优先级串行线程上做与原监听线程相同的处理；`StatsPipeEventListenerLoopThread()` 保留为立即返回；`ShutdownStatsPipe()` 先排空队列再关库；`CurrentStatsSessionId()` = 审计会话 id。
- **skin**：原样（测试里只改了测试自己拼的 `\\` 路径）。
- **user-dictionary-replay / dictionary-build**：原样，`main(argc, char**)` 包一层；摘要换 CommonCrypto。
- **settings（非界面）**：
  - `dictionary_manager`：`\\` 路径拼接改 `/`；清词库缓存通知见下。
  - `dictionary_validation`、`zip_archive`、`update_channel`、`neural_model`、`lattice_model`：原样（`std::min` 的 `uint64_t`/`size_t` 混用加了显式转换）。
  - `model_download`、`collocation_model`：WinHTTP → `HttpClient`（相同的超时、重定向、Range 探测、停滞判定：接收超时 = `CURLOPT_LOW_SPEED_TIME` = `kStallTimeoutMs`）；`IFileOpenDialog` → `PromptOpenFile`。macOS 上被映射着的模型文件可以直接删除 / 原子替换，所以「待重启再删 / 再落位」的分支实际不会走到（逻辑保留）。
  - `update_check`：清单仍是 `https://msime.app/update.json`，但 macOS 读 **`macosInstallerName` / `macosInstallerSha256`** 两个新字段（包名约定 `MetasequoiaIME_macOS_v<版本>.pkg`，挂在同一个 GitHub Release），没有这两个字段就视为该版本没有 macOS 包；`LaunchPendingInstaller` 用「安装器」打开 .pkg。**需要 settings 负责人配合**：`native_settings_update_download.cpp` 的 `IsInstallerName` 要接受这个 .pkg 名，下载要改用 `utils/http_client.h`（`NetworkProxy::OpenWinHttpSession` 已不存在）。
  - `user_data_backup`：停 / 启 Server 改为按 bundle id `com.metasequoiaime.inputmethod.MetasequoiaIME` 找输入法进程，经 Aux 发 `StopServerForBackup` 后等它退出；启动 = 直接 launch 输入法 bundle（没有 Watchdog）；大小写折叠 → `CFStringLowercase`；重解析点 → 符号链接。
  - `default_input_method`：TIS。enabled = 输入源已启用；is_default = 当前选中的输入源是水杉；`SetAsDefault` = 注册（必要时）+ 启用 + 选中；`OpenSystemSettings` 打开「键盘」设置页。
  - `input_method_install`：`EnsureInKeyboardList` = `TISRegisterInputSource`（未发现时）+ `TISEnableInputSource`；新增 `RunRegisterProfileIfRequested(int argc, const char *const *argv)` 重载。
  - `game_compat_name`：**不适用**（Valve 游戏按 TSF profile 名白名单判断，macOS 没有对应机制）。保留接口与 `IsValidName`，`QueryStatus` 恒为关、`Apply` 恒失败并给出原因、`RunElevatedApplyIfRequested` 恒 -1。设置页应隐藏该开关。
  - `settings_launcher`：见下。
  - `api_credential_test`、`serial_task_queue.h`、`dictionary_page.h`：原样。

### 对外接口的变化（需要别的模块配合）

- **ipc / input-pipeline**：用 `msime::mac::StartAuxListener(handler)` 代替 Aux 命名管道，handler 在主线程收到与参考实现相同的文本（`ConfigChanged` / `InputSchemeChanged` / `CandidateSkinRefresh` / `RestartServer` / `StopServerForBackup` / `InstallUpdate|<文件名>` / `LangbarRightClick|…`），外加**新消息 `ClearDictCache`**（参考实现是设置进程直接 PostMessage(WM_CLS_DICT_CACHE) 给候选窗，macOS 跨进程走 Aux）。统计：前端直接调 `MsimeStats::SubmitStatsFrame/SubmitStatsEvents`，不再有统计管道。
- **window**：启动时调 `SetImeServerWindowMessageSink(fn(UINT message, WPARAM wParam))`（`config/ime_config.h`，新增）接住原来 PostMessage 给候选窗的 `WM_APPLY_IME_CONFIG`（wParam 1 = 只刷新皮肤）、`WM_APPLY_IME_INPUT_SCHEME`、`WM_REFRESH_CHARACTER_SET`、`WM_CLS_DICT_CACHE`，回调在主线程；注册了它，同进程的通知就不再走 Aux。`PostImeServerWindowMessage(msg, wParam)` 也可直接用。另需 `SetWindowUtilsHwndHooks(...)`（见上）。
- **settings（设置 app）**：`OpenSettingsApplication/OpenSettingsAboutApplication/CloseSettingsApplication` 在设置 app 已运行时改发分布式通知 `com.metasequoiaime.MetasequoiaImeSettings.activate/.about/.quit`（常量在 `settings/settings_launcher.h`），设置 app 要用 `workspace::AddDistributedObserver` 监听；未运行时按 `FindSettingsApplicationPath()`（`METASEQUOIA_IME_SETTINGS_APP` → bundle 的 `Contents/Applications|Helpers|Resources|MacOS` → 可执行文件旁 → LaunchServices）启动，`--about` 作参数。设置 app 的 main 可用 `input_method_install::RunRegisterProfileIfRequested(argc, argv)`。`model_download::PromptForFile(HWND)` / `collocation::PromptForModelFile(HWND)` 的 HWND 被忽略。
- **panels**：表情面板 / 手写板 / 屏幕键盘在进程内，用 `SetInProcessPanelHandlers(InProcessPanel::Emoji|Keyboard|Handwriting, open, close)` 注册，`Open*/Close*PanelApplication()` 在主线程上转调它们。
- **voice**：`NetworkProxy::OpenWinHttpSession` 已移除（WinHTTP 不存在），代理统一用 `NetworkProxy::ApplyToCurl` 或 `NetworkProxy::SystemStaticProxy()`。
- **macos（bundle）**：链接 `msime_server_core` + msime_voice；拷 OpenCC / cpp-pinyin 资源（见「构建」）；设置 app 放 `Contents/Applications/`；进程启动时调 `InitializeSpdLog()`。
- **engine 负责人**（只记录，没改 engine）：`user_dictionary_journal.cpp` 的默认日志连接缓存按路径比较。POSIX 上目录被删掉重建后同一路径对应新文件，缓存的连接却还写着已删除的 inode（Windows 上目录删不掉所以不出现）。产品路径里替换日志前都先调 `close_default_user_database()`，测试里由测试脚手架调；建议缓存时记下 `st_dev/st_ino` 并在命中时核对。
- **配置模板**：`resources/default_config/config.default.toml` 仍是 Windows 的字体默认值（`Segoe UI`、`Microsoft YaHei`），macOS 上会回落到系统字体；是否改成 `PingFang SC` / `SF Pro` 需要产品决定（改模板会影响 MergeConfigIntoTemplate 的基线）。

### 与参考实现的已知差异

- 日志、诊断日志位置（`~/Library/Logs/MetasequoiaIME`）；凭证前缀 `keychain:`；`game_compat_name` 不适用；「默认输入法」语义是「已启用并选中」；更新包是 .pkg、清单字段不同；剪贴板监视是 500ms 轮询（最长约 0.6s 才进历史）；系统代理只取静态 HTTP/HTTPS 代理（与参考实现一样不解析 PAC）；`CheckFullscreen` 判断的是前台 app 而不是传入的窗口；独占全屏判定恒 false；缩放恒为 1。

### 测试（`server/cmake/tests.cmake` 的 server-core 一节，`ctest -L server-core`）

- fixture `server_core_test_data` 每次从本机词库克隆（`cp -c`）一份到 `build-*/test-data/metasequoiaime`（msime.db、english.db、dict_japanese.dat、`app.msime.macos/EngineResources.bak-20261008/others.db`、helpcodes、assets/tables、assets/config/config.toml），只读用户真实目录；凭证用例用每个可执行文件自己的钥匙串文件（`METASEQUOIA_IME_KEYCHAIN_PATH`），不碰登录钥匙串；Aux 用测试端口名。
- `server_core_tests`（`msime_server_core_tests`）：参考实现 MetasequoiaImeServerTests 里属于本模块的 47 个源文件加 test_custom_shuangpin，**443 个用例全过**。其中 16 个文件按 macOS 改写后放在 `server/tests/mac/core/`（同名，文件头注明改了什么）：测试自己拼的 `\\` 路径、DPAPI 前缀、起子进程方式、select 的 nfds、WAL 库只读打开、「文件被占用」相关的 3 个用例改为 macOS 文件语义（映射中可删除 / 原子替换），以及测试脚手架在删临时目录前关掉引擎缓存的日志连接。`test_custom_shuangpin` 需要参考仓库 `docs/custom-shuangpin.example.toml`，找得到才编进来（本机找得到）。
- `chinese_converter`（2 例）、`traditional_conversion`（11 例）：真实 OpenCC 字典，全过。
- `process_priority`、`thread_priority`：macOS 版（Darwin 后台状态、QoS），全过。
- `server_core_platform`：新写的平台层用例 14 个（Aux 进程内 / 跨进程、配置通知投递、钥匙串凭证与篡改检测、具名锁含跨进程、单实例、加密向量、系统代理解析、剪贴板历史存储、cpp-pinyin 词典、CoreText、屏幕贴边），全过。
- `cloud_ime_network`：默认跳过；`MSIME_NETWORK_TESTS=1` 时真实联网，跑过一次通过。
- 未移植（属于别的模块或需要窗口）：ipc/window/voice/session 的用例、`test_update_download`（settings/native）、`test_candidate_skin_tokens`/`floating_toolbar_skin`（依赖 window）、`test_ai_vendor`/`test_voice_*`、设置窗口 UI 用例。
- 运行过程中的一次失误：早期一次未带测试环境直接运行测试程序，在登录钥匙串里建了 `com.metasequoiaime.credential-protection(.ctest)` 两个测试密钥项，已删除；之后测试程序在没设环境变量时也会自动改用临时钥匙串文件（`win_test_compat.h` 的保险）。

## input-pipeline（ipc + IMK 前端）

### 架构
- 一个进程：`msime-macos.app`（IMK，LSBackgroundOnly）。`macos/src/app/main.mm`：`InitializeSpdLog` → 把随包数据装进数据目录（`AppData::InstallBundledAppData`，对应安装程序的 [Files]）→ 检查词库（缺了打 error 日志，提示 `scripts/fetch-dictionaries.sh`）→ `StartImeService()`（`server/src/ime_service.h`，即参考实现 WinMain）→ `IMKServer`（连接名读 Info.plist 的 `InputMethodConnectionName` = `<bundleid>_Connection`）→ `NSApp run`。
- 线程：AppKit 主线程 = 参考实现的 TSF 线程 + 候选窗 UI 线程；**server 线程**（`FanyImeInproc`，串行执行原 Main 管道读线程的帧处理）；**worker 线程**（`FanyNamedPipe::WorkerThread`，原样）。主线程从不同步等 server。
- 传输：`server/src/ipc/inproc_transport.h`。前端 `Connect(weak sink)` 拿 client_id（= pid<<32|序号），`PostMain(frame)` 投 FIFO 到 server 线程；回复 / worker 帧经 `ClientSink::OnReply/OnWorker` 回到主线程。hello/能力协商、activation epoch、焦点令牌（ClientActivated 的 request_id → FocusSessionReady）语义不变；进程内前端声明全部能力位。唯一新语义 `OnRequestSettled(request_id)`：worker 处理完（或丢弃）一个 KeyEvent/InputStateAction 后发出，保证排在它的全部回复之后——代替 TSF 侧 50ms 软等待 / 1500ms 上屏窗口（兜底定时器仍是 1500ms）。Diagnostic / Stats 管道 → `SubmitTsfDiagnosticLines` / `SubmitStatsFrame`（main.cpp 接到 `MsimeStats::SubmitStatsFrame`）。Aux → `msime::mac::StartAuxListener` → `FanyNamedPipe::HandleAuxMessage`（含新消息 `ClearDictCache`）。
- 前端（`macos/src/core`，纯 C++）：`TextService` = `CMetasequoiaIME`，一个 IMK 控制器一个。`CompositionEngine` = `CCompositionProcessorEngine`（分类 / 缓冲 / 标点 / 模式 / preserved key）。IMK 胶水（`macos/src/imk`，ObjC++ 只做薄层）：`MSInputController`、`ImkTextClient`（TextClient 的 IMK 实现）、`key_translation.cpp`、菜单。`ImeSession`（`imk/ime_session.h`）是不含 Win32 类型的接缝。
- 按键模型：每个 IME 自己的键都进延迟 FIFO（同参考实现）；健康路径同步排空。发给 server 的键：处理函数要读回复的（空格 / 数字 / 标点 / 候选键 / 造词态退格 / pinyin 预编辑……）等 `OnRequestSettled` 再跑处理函数；不读回复的（raw 预编辑下的字母、光标移动）立刻应用。等待期间到达的键按投影状态（`_ClassifyDeferredKeyDown`，原样）同步决定吃不吃。读不到上屏回复 = 参考实现的「已送达、结果不明」→ 丢键 + 会话重置（DeferredKeyFailurePolicy 原样）。
- 组字：TSF 组合 ↔ IMK marked text。`_compositionText` 记组合文本，处理函数结束时 `_FlushMarkedText` 推给宿主；`_TerminateComposition` = `insertText`（上屏，统计在这里计数），取消 = 清 marked text。候选窗位置：`attributesForCharacterIndex:0 lineHeightRectangle:` 换成左上原点坐标、取行底边（= 参考实现 Global::Point）。候选窗由 server 画：前端只发 Show/Move/Hide（CandidateListUIPresenter 的会话部分）。
- 生命周期：`activateServer` → Connect（首次）+ hello + `ClientActivated(新令牌)` + 状态快照（`SetForegroundClient` 代替 GetForegroundWindow 判断）；`deactivateServer` → 组合上屏 + `ClientSuspended`；`commitComposition` → 组合上屏；TIS「当前输入源变了且不是本输入法」→ `ClientDeactivated`（终止停用）。从菜单栏切走时，活跃的控制器可能在通知到达前就已挂起并释放，所以通知处理最后还会调用 `NotifyInputMethodDeselected`，由 server 自己收掉剩下的路由，否则工具栏会留在屏幕上。切到 ABC 这类键盘布局时系统不发 `deactivateServer`，切回来也不再发 `activateServer`，所以控制器另记系统视角的激活状态（`_serverActive`），在切回本输入法的通知或下一个按键到来时重新激活会话。
- 按键翻译：物理键 kVK_* → 参考实现的逻辑键值（`imk/key_codes.h` 的 `KeyCode::kKey*`，数值同 Win32 VK；字母随布局）。Control→Ctrl、Option→Alt、Command→Win；Command 组合一律交还宿主。字符取 `characters`（Option/Command 时取 `charactersIgnoringModifiers`，Ctrl 时同 ToUnicode）。Shift / Ctrl 单按切换来自 `NSEventTypeFlagsChanged`；Caps Lock 边沿同样来自 FlagsChanged。
- 统计：char_classify（C1_PUNCT|C1_SPACE → CoreFoundation 标点 / 符号 / 空白集）+ 队列 + 帧，原线格式交 server。安全输入：`IsSecureEventInputEnabled()` 代替密码 InputScope（只用于 AI 上下文的 SensitiveField 标记）。
- 随包资源（Contents/Resources）：`app_data/`（pinyin.txt、helpcode.txt、dict_pinyin.dat、config.default.toml、helpcodes/、radical/decomposition.txt、assets/settings）启动时装进数据目录（config.toml 只在缺失时生成；skins/default 覆盖、其他皮肤只补缺）；`skins/`、`assets/audios`、`assets/opencc`（MSIME_OPENCC_RUNTIME_FILES）、`dict/`（cpp-pinyin）、图标、InfoPlist.strings。词库由 `scripts/fetch-dictionaries.sh` 按 `macos/product-lock.json`（MSIME-Engine `dict-v1.0.0`）下载并校验 SHA-256，已有文件不覆盖；`scripts/build-others-symbols.py` 从 `macos/symbol-sources.lock.json` 钉住的 msime-dictionary 符号源重建 `others.db` 的 `symbol_catalog` 与 `symbol_code`（release 的 `others.db` 没有 `symbol_code`，不重建就没有 S 模式与符号混输）；`BUNDLE_DICTIONARIES=1 scripts/build.sh` 把更新后的词库打包进 app，`app_data.cpp` 启动时只给旧安装的 `others.db` 补建这两张表（保留已有词表）；`verify-macos.sh` 检查新装和补建两条路径。

### 文件
- 重写：`server/src/ipc/inproc_transport.{h,cpp}`（新）、`ipc.{h,cpp}`（端点换成进程内，状态机原样）、`event_listener_pipes.cpp`（传输部分；路由逻辑原样）、`server/src/main.cpp`（ime_service.h）、`window/window_stub_mac.cpp` + `window_stub_panel_mac.{h,mm}`（**临时**候选窗）、`window/window_bridge_mac.h`（接缝）。
- 原样 / 小改：`event_listener_keys/candidates/selection/async_candidates/task_class/worker.cpp`（worker 加 `ScopedRequestSettlement`；include 换成 window_bridge_mac.h）、session/（`session_factory.cpp` 的 `\\msime.db` 改用 filesystem 拼接）。
- 前端移植：KeyEventSink*.cpp → `text_service_keys.cpp`；KeyHandler.cpp / KeyStateCategory.cpp / CandidateListUIPresenter.cpp（处理函数）/ Composition*.cpp → `text_service_handlers.cpp`；MetasequoiaIME.cpp / IpcWorker.cpp / Ipc.cpp（客户端）→ `text_service.cpp`；CompositionProcessorEngine*.cpp → `composition_engine.cpp`；Globals / FanyUtils（配置读取）/ 按键策略头 / Statistics → `tip_globals`、`tip_config`、`key_policies.h`、`stats_collector`。
- 没有移植（macOS 无对应物）：UI-less 宿主路径、语言栏、mintty 键盘钩子、显示属性 GUID、ITfThreadMgr 事件 sink；SendInput 的智能标点退格改写（宿主不能原地改写时退回插入空格）。

### 验证
- `ctest -R input_pipeline`（`msime_input_pipeline_e2e`，26 项断言）：假 IMK 客户端 → TextService → 真 server 线程 / worker / 引擎 / 克隆词库：nihao+空格→你好；shi+2→时；shi+=（翻页）+1→使；退格、Esc 取消；无组合「,」→「，」；组合中「.」翻页不上屏；nihao+Shift+1→你好！；Shift 单按切英文（字母交还宿主）、组合中 Shift 原样上屏 ni。全过。
- 安装：`scripts/install.sh`（Apple Development 签名）→ TIS 列表里 `com.metasequoiaime.inputmethod.MetasequoiaIME.Chinese enabled=1 selected=1`；进程常驻无崩溃；TextEdit 里经 osascript 打 nihao␠shi2 → 「你好时」；CGEvent 发 Shift 单按：「nihao」原样上屏后切英文、abc␠、再切回、zhongwen 退格 n␠ → 「nihaoabc 中文」。（System Events 的 `key down shift` 不产生 FlagsChanged，测 Shift 要用真正的 CGEvent。）

### 需要别的模块配合 / 已知差距
- **window**：实现 `server/src/window/window_bridge_mac.h`（`ImeWindowPostMessage` / `ImeWindowIsWindow` / `CreateImeWindows` / `DestroyImeWindows` / `InitServerCapsLockState` / `GetServerCapsLockState` / `SyncServerCapsLockState` / `RestartServerProcess`），并在 `CreateImeWindows` 里 `SetImeServerWindowMessageSink`。`ipc.cmake` 在 server 目录末尾（`cmake_language(DEFER)`）检查 `msime_server_window`：存在就链接它并不再编 stub；之后删 `window_stub_mac.cpp`、`window_stub_panel_mac.*`。ipc 代码里的 `PostMessage/IsWindow` 经 `event_listener_internal.h` 的宏落到这两个函数。
- **settings**：`msime_settings`（update_download）不存在时，`macos/` 用临时的 `src/app/update_download_stub.cpp` 满足 update_check 的引用（不下载）。目标出现后自动不用。
- **voice**：输入法进程链接 `msime_voice`（也经 ipc.cmake 的推迟链接）；`MSIME_VOICE_OVERLAYS` 在本地构建里要关（`d2d1.h` 未就绪），`scripts/build.sh` 传了 `-DMSIME_VOICE_OVERLAYS=OFF`。
- 菜单（IMK `menu`）与自绘托盘菜单共用同一组入口，依次为悬浮工具栏、输入方案、表情/符号面板、手写识别板、屏幕键盘、语音输入、设置和关于。输入方案包含全拼、双拼、五笔和词库可用或已选中的注音。
- 差距：成对标点把光标放回两半之间的办法见「真实应用测试与修复（2026-12-27）」；`ImkTextClient` 的文档读写依赖宿主实现 `attributedSubstringFromRange`（终端类宿主读不到，智能标点退回普通插入）。`kitty` 的 `insertText:replacementRange:` 会忽略 `replacementRange`，因此对 bundle id `net.kovidgoyal.kitty` 的原地改写走 `insertText` 文本序列：可打印空格 + 两个 DEL(0x7f) + 替换字符，让 pty 侧终端行编辑器先删掉旧字符再补中文标点（`macos/src/imk/kitty_text_rewrite.h`）；不合成键盘事件、不需要辅助功能授权，但在不把 DEL 当退格处理的全屏应用里依赖宿主自身行为；UpdateInstallerReady 只记日志不弹框；`StopImeService` 后进程退出时 server-core 的静态单例析构顺序可能报 mutex 错（e2e 用 `_Exit` 绕开，IMK 进程正常运行时不触发）；只有一个输入模式 `.Chinese`（英文 / 日文靠输入法内部切换）。
- 命名：前端从参考实现搬来的代码仍用 Win32 风格类型（BOOL、UINT、VK_*、HRESULT），等全仓机械改名；新写的 IMK 层不含这些名字（`KeyCode::kKey*`）。

## voice

**Status.** Everything except drawing is ported: capture, Doubao streaming, batch ASR, polish, cue sounds, system audio mute, the hotkey state machine, delivery, and focus/target tracking. Target `msime_voice` (`server/cmake/voice.cmake`) builds. 14 voice ctests pass in `build-voice` (`ctest -R voice`). The wave overlay and result card do **not** draw yet; see "Remaining" below.

**Build.**
- `server/cmake/voice.cmake` adds `engine/voice` itself when `MetasequoiaIme::Voice` is missing, so it does not need `METASEQUOIA_IME_BUILD_VOICE`.
- `engine/voice/CMakeLists.txt` uses the vendored `nlohmann_json` target when it exists. It also gains `platforms/macos/msime_voice_record_probe`, a manual microphone-to-WAV tool. It is not a ctest.
- msime_voice links: Foundation, CFNetwork, AppKit, ApplicationServices, Carbon, CoreAudio, AudioToolbox, AVFoundation, system libcurl and zlib. The app link line must also add `msime_server_core` and `msime_server_ipc` after `msime_voice`. These provide config, log, `utils/common_utils`, `NetworkProxy::ApplyToCurl`, `GetActivePipeClient`, `SendToTsfWorkerThreadClientViaNamedpipe` and `SendVoiceCompositionToTsfWorker`.
- **Repo issue (not voice-owned).** `third_party/nlohmann/include/nlohmann` is a dangling relative symlink (`../Cellar/nlohmann-json/...`) copied from Homebrew. Clean builds that reach `<nlohmann/json.hpp>` without Homebrew's `/opt/homebrew/include` (which `Boost::headers` currently adds) fail. `build-voice` was configured with `-isystem /opt/homebrew/opt/nlohmann-json/include` as a local workaround. The owner of `third_party/` should vendor the real headers.

**API for the IMK frontend (input-pipeline).** Header: `voice-input/voice_input_service.h`. The reference API is unchanged: Initialize, Shutdown, RefreshKeyboardHook, SetImeActive, Start/Stop/Cancel/ToggleRecording, IsRecording. Additions:
- `void VoiceInput::SetFocusedClient(std::uint64_t client_id, std::int32_t pid)`.
  - Call it from `activateServer:` with the same client id the in-process pipe layer returns from `GetActivePipeClient().client_id`, plus the client's pid (0 if unknown).
  - Call it with `(0, 0)` from `deactivateServer:`.
  - It replaces the WinEvent/UIA focus tracking. A result whose client changed during recognition goes to the result card.
  - Tsf-mode commit binds the route only when `GetActivePipeClient().client_id == the reported client`.
- `bool VoiceInput::HandleFlagsChanged(uint16_t keyCode, uint64_t modifierFlags)`, `bool HandleKeyDown(uint16_t keyCode, uint64_t modifierFlags, bool isRepeat)` and `bool HandleKeyUp(uint16_t keyCode, uint64_t modifierFlags)`.
  - Call them first in `handleEvent:client:` (main thread) with the raw NSEvent values. Return YES (eat) when they return true.
  - `recognizedEvents:` must include KeyDown, KeyUp and FlagsChanged.
  - Mapping: Right Option→RAlt, Control→Ctrl, Command→Win, Right Control→RCtrl, Space, Esc, F9.
  - Gestures are the reference ones: RAlt hold, Ctrl+Cmd hold, RCtrl+RAlt hold, Space locks, Ctrl+F9 toggles, Esc cancels.
- `bool VoiceInput::IsGlobalKeyTapActive()`.
  - When the process is already trusted for Accessibility (never prompted), a session CGEventTap replaces the global WH_KEYBOARD_LL hook. It is gated by the same config check.
  - While the tap is active, the Handle* functions return false and do nothing.
  - Without Accessibility, a 25 ms (10 ms tolerance) main-run-loop poll of `CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState)` watches the device-dependent Right Option bit (`0x40`) in parallel with the IMK path. This covers hosts such as kitty with `macos_option_as_alt` that filter Option `flagsChanged` before `NSTextInputClient`/IMK (the frontend never receives the press); duplicate edges from both paths are idempotent in the gesture state machine.
- `VoiceInput::kSyntheticEventTag`.
  - Events the service posts (SendInput and Ctrl+V modes) carry this value in `kCGEventSourceUserData`.
  - The controller must pass such events through untouched, otherwise the posted characters go into the composition engine.
- Delivery opcodes are unchanged: InsertText, UpdateVoiceComposition, CommitVoiceComposition and CancelVoiceComposition go through the ipc functions above.
  - The InsertText chunk size is now `sizeof(data)/sizeof(data[0]) - 1` (element count). This matters because the wire character is char16_t.
- `system_audio_muter.h`: `MuteOtherSystemAudio(unsigned delay_ms = 0)`.

**Bundle (pipeline agent).**
- Info.plist needs `NSMicrophoneUsageDescription`, for example "水杉需要使用麦克风进行语音输入。".
  - The service checks AVCaptureDevice authorization before capture.
  - When the status is undetermined it shows the TCC prompt and ends that attempt.
  - When access is denied it shows a notice.
- SendInput and Ctrl+V delivery need Accessibility ("post events"). The service requests it once (`CGRequestPostEventAccess`) the first time such a delivery runs. Without it, text goes to the result card. Tsf mode needs no permission.
- Copy `server/assets/audios/start.mp3` and `end.mp3` to `Contents/Resources/assets/audios/`. The lookup order is data dir `assets/audios`, then bundle Resources, then next to the executable.

**Differences from the reference.**
- **Capture.** miniaudio with the CoreAudio backend, f32 mono 16 kHz. Unchanged code.
- **Doubao streaming.** The system libcurl 8.7.1 has no ws/wss support, so WinHTTP WebSocket is replaced by `voice-input/mac/websocket_mac.{h,mm}`, a blocking NSURLSessionWebSocketTask wrapper.
  - Timeouts: 10 s for connect and a 30 s receive idle time, as with WinHttpSetTimeouts.
  - Proxy: `[network]` mode none/custom/system maps to `connectionProxyDictionary`.
- **Batch ASR and polish.** libcurl, unchanged.
- **System audio mute.** macOS has no public per-process session mute, so the whole default output device is muted (or its volume set to 0 when the device has no mute control).
  - Because our own cues would also be silenced, the mute is applied 450 ms after the start cue (the audible part of start.mp3 ends at 0.4 s).
  - The previous state is persisted to `<data dir>/voice_system_audio_mute_state.txt` before the device is touched. `Initialize` restores from that file after a crash.
- **SendInput.** One CGEvent key-down/up pair per code point with `CGEventKeyboardSetUnicodeString` (surrogate pairs for non-BMP characters), using a private event source.
- **Ctrl+V.** NSPasteboard plus Cmd+V (kVK_ANSI_V). This adds a restore the reference did not have: every pasteboard item and type is saved, and the saved contents are put back 0.8 s after the paste, but only if the pasteboard change count is still ours.
- **Message window.** Replaced by closures posted to the main queue. Shutdown advances an epoch so queued messages are dropped, as DestroyWindow did. `ForceReleaseRAlt` is a no-op: an eaten flagsChanged never leaves a modifier stuck.
- **MessageBoxW.** Replaced by `CFUserNotificationDisplayNotice`, which is non-blocking.
- **Overlay anchor.** Uses the screen of the focused client's front layer-0 window (from CGWindowList; no permission needed), falling back to the mouse screen. DPI is fixed at 96 (points).
- **Known limitations.**
  - Ctrl+Cmd+Space is the system emoji-picker shortcut in many apps; it can win over the Space lock for the Ctrl+Cmd gesture.
  - F9 needs Fn on Apple keyboards unless "use F1, F2… as standard function keys" is on.
  - Without Accessibility, Esc and hold-release are only seen while this IME is the active input source. Right Option hold is additionally polled from the HID modifier state so hosts that swallow Option `flagsChanged` before IMK (kitty with `macos_option_as_alt`) still trigger it without Accessibility.

**Tests.** All are in `ctest -R voice`.
- Reference tests compiled unchanged: `voice_target`, `voice_commit_policy`, `voice_result_card`, `voice_control_dispatch`, and `voice_protocols` (composition_pipe, providers, batch_protocol). `voice_service_lifecycle` uses the reference generator; its `extract_body` helper is in `voice-input/tests/generate_reconnect_fixture.py`.
- `voice_overlay_layout`: the reference test plus RECT helper macros.
- `voice_lock_recovery`: a macOS port of the reference test. It runs the real control queue and gesture entry, pumps the main run loop, and adds kVK/flags translation cases and an IMK-entry Right Option hold/lock/Esc case. 32 cases.
- New: `voice_websocket_mac` (the real NSURLSession wrapper against a loopback RFC 6455 server) and `voice_doubao_loopback` (DoubaoAsrClient end to end: auth headers, gzip binary protocol, 200 ms packets, negative final sequence, partial callback, connection failure).
- New: `voice_system_audio_muter` (crash-state recovery, cancelling a delayed mute). With `MSIME_VOICE_TEST_REAL_DEVICE=1` it also mutes and restores the real device; this passed on the development machine.
- engine/voice: `voice_audio_contract`, `voice_http_contract` and `voice_capture_lifetime` pass.
- Manual: `msime_voice_record_probe /tmp/x.wav 1` recorded a 1.02 s, 16 kHz, mono, Int16 WAV from the terminal, which already had microphone permission.

**Remaining.**
- **Overlays.** `wave_overlay.cpp` and `voice_result_card.cpp` are untouched reference code, built only when `MSIME_VOICE_OVERLAYS=ON`. That option defaults to ON once `ui/compat/d2d1.h` and `dwrite.h` exist, but they will not compile until both of these exist:
  - (a) the ui/compat D2D/DWrite implementation, which at the time of writing has headers only and fails to build;
  - (b) a host-window path for raw `RegisterClassW`/`CreateWindowExW` windows with `WS_EX_LAYERED|TOPMOST|NOACTIVATE|TOOLWINDOW`, `SetLayeredWindowAttributes` (alpha), `DwmExtendFrameIntoClientArea`, `CreateHwndRenderTarget`, BeginPaint/WM_PAINT, SetTimer/WM_TIMER, the mouse messages (incl. TrackMouseEvent/WM_MOUSELEAVE, WM_MOUSEWHEEL, WM_SETCURSOR, WM_MOUSEACTIVATE), WM_DPICHANGED/WM_DISPLAYCHANGE/WM_SETTINGCHANGE, PostMessageW to the window, and OpenClipboard/SetClipboardData for the card's Copy button. They should be ported onto msimeui's host window once ui exposes one; the alternative is a thin NSPanel host in voice-input/mac driving the same D2D drawing code.
- **Fallback until then.** `voice-input/mac/voice_overlay_fallback_mac.cpp` implements the same WaveOverlay and VoiceResultCard interface. The overlay is state only and nothing appears on screen. The result card copies the text to the pasteboard and posts a notice, so no result is lost.
- **Not verified.** Doubao, OpenAI, SiliconFlow and Groq were not tested against the real services (no credentials). IMK key handling inside a real host app has not been tested (the frontend does not exist yet).

## window

## settings

### part B 页面（输入 / 辅助码 / 快捷键 / 皮肤 / 统计 / 工具 / 语音 / 帮助 / 模型下拉）

- 文件：`server/src/settings/native/native_page_{input,helpcode,shortcut,skin,skin_common,skin_widgets,stats,tools,voice,voice_fields,help,help_widgets,model_combo}`，新增 `native_page_host_mac.{h,mm}`（AppKit 胶水）；源文件清单 `server/cmake/settings_pages_b.cmake`（`MSIME_SETTINGS_PAGES_B_SOURCES`，绝对路径）。全部先过了 `scripts/apple-graphics-rename.py`。在 `build-settings-b` 里作为 `MetasequoiaImeSettings` 的一部分全部编译通过（C++20；尚未链接，等 part A 的文件编完）。
- 改动点（其余逐行同参考实现）：
  - `native_page_help_widgets.cpp`：`RunInBackground` 的完成通知由 `PostMessageW(hwnd, BackgroundJobMessage(), id, 0)` 改为 `msime::mac::PostToMainThread([id]{ CompleteBackgroundJob(id); })`；`BackgroundJobMessage()` 不再 `RegisterWindowMessageW`，返回固定值 `WM_APP + 0x3B0D`，窗口过程里对它的分支（part A 的 `native_settings_window.cpp`）保留无害，可删。
  - `native_page_skin_common.cpp`：`SystemPrefersLight` 读注册表 → `msime::mac::IsSystemAppearanceLight()`。
  - `native_page_stats.cpp`：`IsIconic(hwnd)` → `IsHostWindowMiniaturized(GetNSWindow(hwnd))`；`native_page_help.cpp`：`GetForegroundWindow() == hwnd` → `IsHostWindowForeground(GetNSWindow(hwnd))`（app 在前台且该窗口是 key window）。
  - `native_page_voice.cpp`：内置润色提示词 `u8R"(...)"` → `R"(...)"`（C++20 下 u8 字面量是 `char8_t`）。
  - 帮助页：游戏兼容一节在 macOS 上不显示（`kShowGameCompat = false`，代码保留；也不再发 `gameCompatRequest`）；简介、「快速上手」、默认输入法的说明文字改为 macOS 说法（Control+Space、「键盘 → 输入法」、「已启用并选中」）。
  - 快捷键页：「修改或关闭 Ctrl+Space（系统）」的步骤改为 macOS 系统设置「键盘 → 键盘快捷键 → 输入法 → 选择上一个输入法」。
  - 语音页：快捷键标签按 voice 模块的映射改名（RAlt → 右 Option，Win → Command，Ctrl → Control），上屏方式标签 TSF/SendInput/Ctrl+V → 输入法上屏 / 模拟键入 / Command+V；配置键不变。
- 依赖 part A（`native_settings_bindings.cpp` 等）实现的 `model->Post` 动作：`apiCredentialTest`、`clearAll`、`collocationModelStatusRequest`、`configRequest`、`configUpdate`、`defaultImeRequest`、`latticeModelStatusRequest`、`neuralModelStatusRequest`、`openDirectory`、`openExternalUrl`、`openHelpcodeDirectory`、`openShuangpinDirectory`、`openSkinDirectory`、`overview`、`restartServer`、`skinCatalogRequest`、`statsRequest`（打开目录 / 网址应走 `msime::mac::workspace`）。另依赖 `skinpreview::SetImageLoadWindow(hwnd)` 照旧由窗口设置。控件 API 全按参考实现使用，未改签名。
- 已知缺口：没有运行 / 截图核对（app 还链接不了）；快捷键页「高级」一节的组合键标签（Ctrl/Alt/Win）仍是参考实现的写法，待 IMK 前端定下 macOS 上的实际按键后再改；字体名（Consolas、Segoe UI、Microsoft YaHei UI）保留，由 msimeui 映射到 Menlo / 系统字体 / PingFang SC。

## panels

- `msimeui` 在 macOS 上通过非激活窗口承载候选列表、悬浮工具栏、菜单、光标状态、表情、手写、屏幕键盘、录音波形和结果卡片。`scripts/verify-macos.sh` 保存普通和带辅助码的候选窗等 10 张窗口截图与 16 个设置页面的 PNG。工具栏测试先注册前台客户端，再验证激活时可见、停用后隐藏。设置程序通过 Aux 请求主进程显示手写或屏幕键盘。
- 翻页辅助码支持五组独立快捷键，默认关闭。前端逐键读取服务端恢复的输入串，退格可恢复原页、高亮和候选次序。测试覆盖实体键码映射、连续退格、热更新，以及双拼末尾、句中和直接辅助码。
- 离线包从 `dict-v2.1.19` 的 `msime-wubi.db` 提取 98 五笔和新世纪五笔。启动时只补缺失的表，测试模拟删去一张表后再次启动，确认其他码表的自定义条目仍保留。五笔调频默认关闭，三种码表使用独立的调频上下文和词库日志。
- 设置页快捷键按实际映射显示 Command 和 Option。屏幕键盘的 Command 键紧邻空格键。退出时先释放当前会话和临时模式保留的会话，再进行静态析构。输入链路测试已经移除 `_Exit`，应用的 `--check-bundle` 在隔离配置下覆盖正常启动和退出。

## 对照 Windows b95061eb1bf91968071e3c7418b90c367d983aad 的设置页进展

- 设置侧栏现有 18 页。「整句与云候选」包含整句模型下载、云候选和 AI 联想。「翻译与英文候选」包含候选词翻译和英文补空格。「高级」集中管理默认输入法、代理、进程、日志和本地备份。搜索和外部跳转会把选中的侧栏项滚动到可视区域。
- 输入页按模式和方案显示配置。全拼和双拼共用调频方式，五笔和日语各自保存，触发频次与线性步长共用。英文候选模式下选词补空格默认开启。悬浮工具栏新增可选的手写识别板按钮，默认隐藏。
- 候选窗支持横排固定宽度和竖排固定高度（屏幕的 1/8 到 3/4）。尺寸上限统一由 `window/candidate_layout_limits.h` 计算。放不下的候选由界面通过 `EnqueueCandidatePageFitted` 回报给工作线程，再划到下一页。字号过大、一页超出窗口上限时也走这条路径。版式、字号、字体或皮肤变化后，已测得的每页个数会作废。
- 输入细节：二三候选键（; 与 '、左右 Shift、左右 Control，全拼单引号选第三候选另开）。左右修饰键由 flagsChanged 的键码区分；有输入时单按松开会选词，不再切换中英文。分号与双拼辅助码的分号引导键互斥。中英文间自动加空格由前端在上屏时读取宿主光标两侧的文字（`TextClient::ReadTextBesideCaret`），读不到时用最近一次写入的记录；词条内部与造词前缀交界处由 Server 补。「离开时清除未选词的拼音」作用于 deactivateServer、commitComposition 和切走输入法。豆包「二遍识别」（enable_nonstream）只在双向流式接口下生效。
- 英文候选翻译与音标：中文候选和英文候选各有翻译开关、目标语种、在线服务和词性/单条释义设置，老配置升级时沿用原来的中文设置。新增免费的哔哩哔哩 Index-Translate，出厂默认改用它。候选窗可在译文前显示 english.db 的音标，译文字体和字号可单独设置（字号上限暂随候选字号为 32）。配置写入改为只认独占一行的段头，避免注释里的 `[translation].xxx` 把新键插错段。
- 外观与日语：新增选中候选文字色和底色开关、设置窗口繁体显示（msimeui 显示文字转换加 OpenCC），悬浮工具栏拖动后记录位置（旧的 NSWindow 自动保存位置迁移进配置）。日语补齐行内与候选窗预编辑样式、按假名移动删除、JIS 假名直输和 Ctrl+Shift+R 中日切换。按键入口把 kVK_* 物理键码换成同位置的 Set 1 扫描码，¥ 和 ろ 键也交给输入法，已选部分在 IMK 里显示为粗下划线。
- WebDAV / S3 用户数据同步：移植 `[sync]` 配置段（密码与密钥走钥匙串加密）和 `remote_store_*` 传输层（libcurl，SigV4 的哈希与 HMAC 改用 CommonCrypto）。`sync_merge` 按日志合并词库、按键合并配置，`sync_service` 按设备分目录。备份模块补上去凭据导出、合并导入和用户词库合并回放，设置侧栏新增「数据同步」页。自动上传与参考实现一致，暂未接入。还没有对真实的 WebDAV 或 S3 服务端手工验证。
- 菜单栏与切换提示：菜单栏只显示一个带彩色 logo 的「水杉」输入源项；英文模式在 Info.plist 中隐藏，仅作 Shift 切换的内部状态。切换中英文时不再调用 IMK 的 `selectInputMode:`（它会让系统弹出带输入源图标和文字的提示框），改由 Server 的 `CaretStateIndicator` 在光标旁自绘「中」或「英」；`general.caret_state_indicator` 当时默认开启，2026-12-24 起新装默认关闭。
- 仍待移植：`ai_assistant.candidate_position`（依赖候选重排 PlaceAtFirstPageEnd）、日语 F6–F9 换写法、日语候选键与独立日文标点。`general.clean_mode` 与 `general.enable_emoji` 在参考实现里没有代码读取，属于废键。`scripts/verify-macos.sh` 按页面 ID 校验截图，并在临时配置中开启手写识别板按钮。

## 对照 Windows ee9baa2350bee7d1c46556b675cc6b7f1bf51991 的集成进展

- 输入链路新增注音、英语 Phonex 和系统拼写建议，更新日语候选模型、辅助码、日期时间开关及拆字读音。词库管理支持 Rime、LibIME 文本和二进制导入。`scripts/build-zhuyin.py` 校验并构建 1440 个注音音节、26097 个单字条目和 162082 个词组。
- `apple_device` 使用 Speech 框架并要求设备端识别，禁用在线润色，识别语言选自动时跟随系统区域。录音会话固定使用启动时的配置。语音控制测试使用模拟采集和识别器，不会请求麦克风权限。Windows 版 sherpa-onnx 模型安装与流式识别仍待移植。
- 在 CMake 初始化编译器前设置最低系统版本。Zstandard 1.5.7 从校验过的源码编译，避免较新 Homebrew 静态库提高最低系统要求。`scripts/package-arm64.sh` 仅构建 Apple Silicon 版，校验主程序、设置程序和注册工具均为 arm64。三个标有 `UNVERIFIED-DEMO-ONLY` 的皮肤仅在源码中保留。
- Release 构建通过 57 项 CTest，包含真实云候选请求。打包检查使用临时中文数据目录，第二次启动验证自定义配置标记和测试表仍存在。未在 macOS 13 实机或注册后的多应用 IMK 焦点切换场景验证。安装、自动更新、公证和兼容层清理的状态以根目录 README 为准。

## 对照 Windows f27b27d9 的设置界面改版与 f27b27d9 / 7eaf8e74 / 9d0b3c71 对齐

- 设置窗口按 `ui/docs/settings-design-reference.html` 重做：页面 1.1 倍渲染（标题栏保持真实像素）、1px 窗口描边与圆角、分组侧栏与 lucide 图标、Reshaped 控件（开关 / 单选 / 复选 / 下拉 / 按钮 / 输入框 / 数字步进 / 展开器 / 卡片 / 表格 / 分页 / 弹窗）、浮层自动隐藏滚动条与悬停加宽、按颜色着色的阴影、搜索框与悬停提示。设计稿的 macOS 模式下标题栏使用左侧红绿灯与 77px 处的 `Settings` 标题；默认窗口尺寸 945×762 point。
- 设计稿对应的 `ui` 改动已移植：`ScrollViewer` autoHide / thumbHoverWidth、`ShadowCache` 着色渲染、`MeasureInLayout` 的 max-width 约束与负外边距夹零、`TextBox` / `TextEditor` 的渲染 DPI、九宫格 round/space 平铺、候选固定词改用文字色而不是旧徽标；新增 `CoreTextLayout4` 的 `wght` 可变字重轴接口。
- 设置页面的旧版式页面（皮肤、外观、词库、实用功能、快捷键、帮助、整句与云候选、翻译与英文候选、搜索/侧栏、控件与窗口壳）全部更新到新设计稿版本；CSS 设置页里缺少的 Windows 功能（DR Dict 词典联动、Windows 程序图标 / 游戏兼容伪装名、sherpa-onnx 本地语音模型管理）在 macOS 保持不显示或换成本机实现（macOS 设备端语音识别）。默认 logo、设置页 ico、面板图标随参考实现改为新版水杉图标。
- 功能对齐：侧栏 19 页分组顺序与图标；词库页支持 Rime / LibIME 多选导入与三版五笔分别导出；快捷短语表补权重列与编辑对齐；统计页按首次可见查询、配置监听改用 weak_ptr；外观页移除固定候选徽标旧开关、候选字号上限对齐到 72、翻译字体列表更新修复；整句与云候选页新增 AI 候选位置（`page_start`/`second` 的 `candidate_position`）配置与候选重排；神经整句模型升级到 v2，旧 model-v1 继续可用并提示更新，支持后台下载完成后的「立即安装」；密钥可留空的自定义接口（`ProviderRequiresToken`）与凭据测试对齐；皮肤页支持排布 / 明暗 / 预览与内置皮肤卡片；全半角转换作用于键盘提交（语音 / 外部插入不转），快捷短语通过 `NormalVerbatim` 回复保持原文；日语契约补 `〜` 固定标点映射。
- 引擎移植了 9d0b3c71 的逐键性能优化（整句词格增量解码、搭配打分记忆化、直接辅助码列复用），并同步了 `character_width.h`、`long_commit_text.h`、`ipc_negotiation.h`、`windows_ipc.h` 等契约头。
- 仍未移植（Windows 专有）：`sherpa-onnx` 本地 ASR 模型下载 / 推理、DR Dict 词典联动、游戏兼容名称；`model_path_cache.cpp` 的逐键模型路径缓存未接入，Mac 版 sherpa 模型也未纳入。


## 对照 Windows a2b8ceed 的皮肤对齐

- `skins/` 与 `examples/skin-examples/` 逐文件对齐参考实现：补齐 `acrylic-glassy` / `mica-glassy` 通透皮肤、`acrylic` / `mica` 的工具栏材质表、`pinned_text`、`selected_bar_width = "0.17em"` 及最新皮肤清单文档。
- 修正候选窗与悬浮工具栏拼接皮肤目录时残留 Windows `\` 分隔符的问题：v2 贴图皮肤、APNG / GIF 挂件、装饰图、背景图、九宫格面板和图片模式工具栏在 macOS 上正常加载。
- 悬浮工具栏补上皮肤的亚克力 / 云母 backdrop（复用候选窗的 `NSVisualEffectView`，随自动隐藏淡出调整透明度）；设置页皮肤目录占位改为 macOS 路径。
- 随包外部皮肤升级沿用 Windows 安装器规则：内容与随包不同时备份为 `<id>.bak` / `<id>.2.bak`… 后替换，相同则保留；`default` 仍每次覆盖。
- 皮肤相关测试从参考实现同步（含 `candidate_skin_catalog_decoration_layouts`），并更新九宫格 `round` / `space` 测试。

## Rime / LibIME 词库导入对齐

- `dictionary_manager.cpp` / `dictionary_validation.*` / `dictionary_page.h` 对齐参考实现：导入其他词库（Rime、LibIME 文本、LibIME 二进制）现在是独立的种子词库，可由设置页单独启停、查询、修改和删除；多选文件导入、按文件名词频名次映射权重、用户删除墓碑和逐条更新均与 Windows 版一致。
- 补齐 webview 契约中的 `seeds` / `listSources` / `setSourceEnabled` / `deleteSource` 与 `sourceId` 字段，设置窗口的种子词库请求可通过协议校验。
- 修复导入外部词库时把 Windows 路径分隔符用于数据目录的残留；macOS 侧测试脚手架在每个临时数据目录结束后关闭缓存用户日志连接。
- 同步 `test_foreign_dictionary.cpp` 与 `test_dictionary_validation.cpp` 的完整导入/种子词库集成用例，全部通过。


## macOS 端 2026-12-20 对齐与清理

- **明确不做的 Windows 专有机制**：新增 [AGENTS.md](AGENTS.md)，明确 macOS 端不实现 UI-less 宿主、游戏兼容伪装名、语言栏、mintty 键盘钩子、TSF Display Attribute GUID、Win32 SendInput 标点改写、profile 图标和旧 WebView2 设置页。删除 `settings/game_compat_name.{h,cpp}` 与设置进程的 `gameCompatRequest` 分支。
- **UI-less 清理**：删除 `IsUiLessMode`、`ApplyUiLessFromPacket`、`SendUiLessCompositionToClient`、`PushUiLessCandidatesToOwner`、`BuildUiLessCandidatePageW`、`UiLessComposition` / `UiLessCandidatesChanged` 常量与 IPC 帧、前端 `UiLessCandidatesChanged` 分支、临时窗口 stub（`window_stub_mac.*`）与 `update_download_stub.cpp`，以及相关契约测试。
- **语音上屏回执（#1625）**：移植 `engine/contracts/voice_insert_receipt.h` 与 `voice-input/voice_insert_receipts.h`；前端声明 `VoiceInsertReceipt` 能力，处理 `InsertVoiceText` 并回执；服务端分块发送语音文本时等待回执，失败时保留结果卡片全文；IPC 校验、断开清理与测试桩同步。
- **提交守卫（#1310）**：移植 `candidate_commit_guard_policy.h`；`CandidateUiState` 记录 `page_input` / `page_prefix_end`，`EnsureCandidatePageForComposition` 在标点与选词提交前校验候选页归属，标点空页回 `OutofRange` 而不是吞预填；空候选 / 空组合的 `Normal` 回复兜底处理。
- **大写字母开头原样输入（#1674）**：移植 `original_input_candidate_policy.h`，服务端组页、翻页扩展、混输合并、选词调频统计与英文槽位学习接入原样输入行规则。
- **逐键模型路径缓存（#1772）**：新增 `session/model_path_cache.{h,cpp}`（POSIX 目录指纹监视 `models/` 与一级子目录），`EngineInputSession::ApplyConfiguration` 逐键复用搭配 / 神经 / 语言模型路径；同时修复 macOS 上神经整句模型仍只认 v2、不回落旧版 `model-v1` 的问题并同步测试。
- **用户词库日志连接**：`user_dictionary_journal.cpp` 默认连接缓存记录 `st_dev/st_ino`，每次命中先校验路径仍指向同一文件，修复目录删除重建后缓存指向已删除 inode 的问题。
- **契约测试**：同步 `windows_ipc_contract.cpp` 的 `FanyImeReplyType::MaxKnown` 期望到 `NormalVerbatim`。

### 仍未移植 / 待办

- **sherpa-onnx 本地语音识别**：运行库 / VAD / 模型包下载与校验、`bz2_tar` / `archive_path` 解包、本地流式识别（`local_asr.*`、`local_asr_catalog.h`）和设置页本地模型管理。目前 macOS 只有系统 Speech 设备端识别；上游运行库资产只有 Windows DLL，需要先提供并锁定 macOS 运行库与对应 SHA-256。
- **DR Dict 词典联动与 macOS 水杉词典**：`dr-dict` 仓库已克隆到 `~/EDisk/CppCodes/dr-dict`；`msime-macos` 的 `DrDictLookup` / `DrDictDock` 与 macOS 版 C++ + WebView 应用尚未移植。当前词典联动设置/入口不显示。
- **繁体写法记录**（#1237）：`traditional_variant_choice_policy.h` / journal 接线未移植，选过排在后面的繁体写法暂不记忆。
- **混输保留与异步结算策略**：`candidate_mixed_english_preservation.h`、`candidate_requery_policy.h`、`candidate_rescore_budget.h`、`mixed_candidates_policy.h` 及异步刷新合并仍按较早快照工作，尚未逐项同步 Windows 的修复。
- **窗口优化**：候选右键菜单避让屏幕边缘（`candidate_menu_placement.h`）与菜单/工具栏指针派发优化（#1657）未同步。
- **工程清理**：Win32 风格类型/命名迁移、`Boost::headers` 的 `/opt/homebrew/include` 收敛、出厂配置模板字体默认值是否改为 `PingFang SC` / `SF Pro`。
- **验证边界**：macOS 13 实机、注册后多应用 IMK 焦点切换、真实云 AI 服务、WebDAV / S3、自动更新全流程与公证尚未验证。


### 异步候选策略与 DR Dict 联动继续对齐（2026-12-20 续）

- **交互冻结改按已绘制代次**：`LatchCandidateUiInteraction` 改用 `candidate_interaction_latch_policy.h` 的 `ShouldLatchCandidateInteraction`，只认屏幕上真正画出的那一版候选。
- **混输与重查策略**：移植 `candidate_mixed_english_preservation.h`、`candidate_requery_policy.h`、`candidate_rescore_budget.h`、`mixed_candidates_policy.h` 与 6 个对应策略用例；混输空结果仍回调以清掉残留 UI 行；`ApplyRescoredOrder` 受每输入 4 次预算限制并在组合边界重置；`RequeryCandidatesPreservingOnline` 用 `VisibleCandidatePageChanged` 决定是否重画；引擎重建候选时保留仍属于当前前缀的混输英文行。
- **DR Dict 协议与配置**：
  - 移植 `utils/dr_dict_lookup_policy.h` / `dr_dict_dock_policy.h`，并针对 macOS 32 位 `wchar_t` 调整 UTF-8 编码。
  - 新增 `utils/dr_dict_lookup.{h,cpp}`、`utils/dr_dict_dock.{h,cpp}`：用 `CFMessagePort`（`com.yldm.drdict.lookup`，消息号 `DRLK` / `DOCK`）发送与 Windows `WM_COPYDATA` 相同的 UTF-8 JSON；查词未运行时按 bundle id `com.yldm.drdict` 启动并传 `--lookup` / `--caret` / `--keyboard`。
  - 新增 `[dr_dict]` 配置键与读取/写入、设置页快照字段；候选窗右键菜单增加「查词典」；候选页快照记下英文候选停靠词，`CandidatePresenter` 在候选卡片显示/隐藏时调用 `DrDictDock::Show/Hide`；主键 Ctrl+Shift+Enter / Ctrl+Alt+Enter 经前端转给 server 查高亮候选 / 当前预编辑。
- **DR Dict macOS 引擎**：`~/EDisk/CppCodes/dr-dict-macos`（原 `dr-dict`）的 `macos-port` 分支提交 `45476e4`，`dr_engine` 与 `dr-dict-cli` 已可在 macOS 编译；WebView 主程序与桥接层仍待移植。

### 仍然待办

- `dr-dict` macOS 的 C++ + WKWebView 主程序 / 弹窗、资源协议与 web 前端桥接。
- sherpa-onnx 本地语音模型下载、bz2 解包与流式识别（需要 macOS 运行库资产锁）。
- 窗口优化（候选右键菜单避让屏幕边缘、指针派发合并）、工程命名与依赖头目录清理、真机验证项。


### 语音输入对齐 ../msime macOS（2026-12-20 续）

- **本地 sherpa-onnx 模型**：移植 `shared/voice/LocalAsr.{h,cpp}`、`LocalAsrHelper.cpp`、`LocalAsrCommandQueue.h` 到 `server/src/voice-input/local/`，新增 `msime-voice-local` helper 目标与 `LocalAsrClient`（stdin/stdout JSON-lines 协议，独立进程加载模型，支持 partial 流式文本、内联预编辑、取消与错误回传）。`resources/voice-runtime.lock.json` 固定 macOS sherpa-onnx 1.13.8 xcframework dylib（SHA-256），`scripts/fetch_voice_runtime.py` 构建时下载校验，bundle 中拷入 `Contents/Frameworks/libsherpa-onnx-c-api.dylib` 与 `Contents/MacOS/msime-voice-local`；`resources/local-asr-models.json` 提供可选模型目录，`scripts/install-local-voice-model.py` 负责下载、校验、解包并最后写 `msime-model.json`。
- **Provider / 配置 / 设置页**：新增 `local` ASR provider 与 `asr_model_path` 配置项；设置页增加「本地模型」选项与本地模型目录输入框；语音设置页补齐 EveryAPI、Mistral ASR 以及 MiniMax / Moonshot / 智谱 / 通义 / 火山方舟 / OpenRouter / 自定义润色 provider。
- **录音设备**：`AudioCapture::start` 支持按 CoreAudio UID 选择输入设备（miniaudio CoreAudio 设备枚举）；新增 `VoiceInput::Platform::CaptureDevices()`，配置新增 `capture_device`，设置页提供录音设备下拉（系统默认 + 可用输入设备）。
- **系统识别**：移植 `../msime` 的 `BackendSpeechAnalyzer.swift/.h` 为 `MSIMEBackend.dylib`；macOS 26 上 `apple_device` 优先走 `SpeechAnalyzer` / `SpeechTranscriber` 设备端识别并自动准备模型，否则回退 `SFSpeechRecognizer`（`requiresOnDeviceRecognition`）。
- **测试**：新增 `local_asr_client` 协议测试（fixture `local_voice_helper_fixture.py`）；语音、输入链路和核心测试全部通过。

### 语音输入仍未对齐 / 平台差异

- 外部 `voice_provider_socket` 路由与 Tauri provider socket 协议未移植（`msime-macos` 没有该宿主通道）。
- 本地模型下载尚未接入设置页内的下载进度/按钮，目前通过脚本安装并选择目录；模型清单中的用户词库热词尚未接入本地 helper 的 `hotwords`。
- 系统 Speech 仍是录完整段后识别（后端使用 `SpeechAnalyzer` 设备端），不是录音期间的实时 partial 上屏；`../msime` 的 NSPanel 波形 overlay 细节与旧版输入框布局仍以 `msimeui` 实现为准。
- 录音时静音仍是静音默认输出设备（已保留崩溃恢复状态文件），不等同于 Windows 的逐会话静音；外部 provider socket、自动更新语音模型未验证。


### 语音模型下载与提示音（2026-12-20）

- 新增 macOS 设置页内的本地语音模型管理（对齐 Windows `localAsrModel*`）：随包 `Resources/local-asr-models.json` 列出模型，设置页显示模型下拉、说明、下载/导入/删除按钮和状态进度；下载在后台线程用 libcurl 流式写入 `.part`，校验大小与 SHA-256 后用 `tar -xjf` 在 staging 解压，复制 `resources/voice-models` 的本地附加资源或下载远端 extra，最后写入 `msime-model.json` 并原子落位到 `<DataDir>/models/voice-asr/<id>`；支持导入已下载的模型压缩包和删除已安装模型。设置页每 700ms 轮询 `localAsrModelStatusRequest` 刷新进度；配置新增 `local_asr_model`，本地 provider 启动时优先使用已安装的 `asr_model_path`，否则解析到模型目录。
- 修复开始提示音被截断：macOS 的 `start.mp3` 时长约 1.46 s，而系统音频静音原先固定在 450 ms 后执行（按 Windows 旧提示音估算）。`CuePlayer` 新增 `start_duration_ms()`，静音延迟改为实际提示音时长 + 120 ms，避免提示音播放中途被静音。

### 性能与并发排查（2026-12-24）

- **配置读写**：`ReloadImeConfigIfChanged` 会在主线程定时器、统计线程、worker 和语音浮层上执行。字符串与结构体全局量改用 `config/config_value.h` 的 `ConfigValue<T>`（自带锁、按值返回），标量改用 `std::atomic`；`GetConfigured*` 不再返回引用。文件变更判断按 `dev/ino/size/mtime/ctime` 加定期摘要（对应参考实现 #1700）。
- **配置应用**：`TIMER_ID_CONFIG_SYNC` 改为按加载代数 `GetImeConfigGeneration()` 与上次已应用的快照比对。以前由别的线程先重载时，主线程会漏掉界面刷新与广播。
- **空闲开销**：语音浮层只在显示时跑 16 ms 定时器；提示音播完 5 秒后停掉 CoreAudio 引擎，不再阻止系统睡眠；前台窗口判断先比较便宜的窗口 ID 列表。
- **导入备份**：导入期间持有具名锁 `MetasequoiaIme.UserDataImport`，被系统提前拉起的输入法进程等锁放开后才打开数据库（最多 120 秒）。
- **更新检查**：官网清单没有登记 macOS 安装包时不再提示新版本；「自动下载更新」在发布 `.pkg` 之前隐藏（`kMacInstallerPublished`）。
- **注音选词**：Tab / Shift+Tab 改为整页翻，首尾页不回绕，与参考实现一致。
- **未移植**：注音共用主候选窗。（繁体写法记忆、日语单独标点已在「对齐 v0.16.0」补上。）

### 新装默认配置与中英文状态（2026-12-24）

- **默认配置**：新装的 `voice_input.asr_provider` 改为 `local`，`general.caret_state_indicator` 改为关闭，与参考实现的安装模板一致。两项都列入 `KeepsPreviousDefaultOnUpgrade`，升级用户保留原值；同时补齐参考实现已有的符号混输、快捷短语、日期时间三类条目。
- **中英文状态**：`input.ime_mode_scope` 以前在 macOS 上不起作用，所有应用总是共享一个状态，切到其他输入法再切回来也不会回到 `default_ime_mode`。现由 `imk/ime_mode_memory.h` 处理：`app` 按应用（bundle identifier）分别记忆，应用退出后忘掉；`global` 全局统一；切到其他输入法时全部清空。

### 对齐 v0.16.0（2026-12-24，参考 `0a3012bf`）

- **语言切换**：`keybindings.trilingual_cycle` 换成「切换输入语言」加「切换目标」，与参考实现同一套键；`engine/contracts/trilingual_input.h` 由 `multilingual_input.h` 取代。旧键不迁移，与参考实现一致。
- **快捷短语**：移除 Shift+K 前缀模式，短语只在普通候选里混排。
- **全半角**：可以让全半角跟随中文 / 日文分别记忆，英文总是半角。
- **日语**：Enter 上屏假名，F6–F9 转写，单独标点，括号候选、自动配对与配对内继续输入（IMK 侧新增 `TextClient::MoveCaretNow`），Home / End 移动光标；中文方案下的临时日语可反向使用（日语方案里按 R 临时输入中文）。
- **V 模式**：字母选词，候选序号显示 a、b、c。
- **繁体写法记忆**：选过、置顶、固定或造词时用过的写法记进用户日志，下次排在这组最前；选回地区默认写法或删除候选时忘掉。写法全被别的底词占走的候选挂在组首的 `attached_items` 上，切换简繁不再丢失。
- **候选整理**：简拼或没打完的输入正好是一个英文词时，隐藏整句猜测；同一输入重排时，emoji、符号、日期等混输行不再先消失再出现。
- **修复**：亲手造的词以前按自动新词入库，30 天后会过期，现在直接正式入库。
- **DR Dict**：设置「高级」页新增词典联动一节，右键「查词典」、两个快捷键与英文释义弹窗均可开关；查词请求带上光标所在行，DR Dict 正在启动时等它的端口开了再发。macOS 版 app 在 `~/EDisk/CppCodes/dr-dict-macos`。
- **仍有差异**：注音的独立按键流与共用主候选窗。

## .pkg 安装包（2026-12-25）

- `scripts/package-pkg.sh <版本> [--local]` 对应参考实现的 `installer/package-simplysign.ps1`，安装器文件在 `macos/installer/`。包名沿用更新检查约定的 `MetasequoiaIME_macOS_v<版本>.pkg`，试装包加 `-local`。
- 只装到用户目录，与 `scripts/install.sh` 位置相同，避免同一 Bundle ID 出现两份。组件设为不可重定位，否则「安装器」会按 Bundle ID 去更新构建目录里的副本。
- 签名启用 hardened runtime，主程序带麦克风权限声明；sherpa-onnx 只留 arm64；去掉指向构建目录的 rpath，断言文本里的源码路径改为相对路径。
- 未验证：Developer ID 签名、公证，以及在「安装器」图形界面里的完整安装。`kMacInstallerPublished` 等首个正式 `.pkg` 写进更新清单后再打开。

## 压缩包安装（2026-12-28）

- `scripts/package-pkg.sh` 同时生成 `.zip`：与 `.pkg` 相同的已签名应用，加上 `macos/installer/zip/` 里的安装、卸载脚本和给 AI agent 看的 `INSTALL.md`。
- 默认保留原签名，只在复制时去掉隔离标记。临时签名每个版本的身份都不同，会让麦克风等授权失效，所以只作为 `--adhoc` 手动选项。
- 未验证：在真实账户里的全新安装和升级（发版测试 IN-09）。

## 皮肤异形窗口的点击穿透（2026-12-25）

- 候选窗、悬浮工具栏、托盘菜单里全透明（alpha 为 0）的像素点击穿透到后面的窗口，PNG / APNG / GIF 挂件、九宫格面板与图片模式工具栏都适用。按像素判定由 WindowServer 完成，动图按当前帧算。
- 前提是从不给这些窗口的 `ignoresMouseEvents` 赋值：赋过一次（包括赋 `NO`）系统就不再按像素判定，整个矩形都接收点击。cloak 因此只改 alpha，alpha 为 0 的窗口本来就不接收鼠标。
- 透明但仍要接收点击的地方用 `msimeui::mac::SetHostHitRects` 垫一层 alpha 1/255 的底：候选内容区、条形工具栏卡片、图片模式工具栏的按钮框与图片轮廓（动图取所有帧的并集，与参考实现的窗口区域一致）。候选右键菜单打开时整个窗口接收点击，点菜单外面才能关掉它。
- 与参考实现的差别：参考实现只有图片模式工具栏是异形窗口，候选窗的透明边缘仍会挡住点击；macOS 上两者都穿透。
- **阴影**：半透明像素会被 WindowServer 算进窗口，画在宿主窗口里就挡住点击。候选窗、工具栏、托盘菜单的卡片阴影改由伴随窗口（`ui/src/mac/ShadowWindow`）绘制：它是宿主窗口下面的子窗口，`ignoresMouseEvents`，随宿主移动、显示、隐藏和淡出，阴影变了才重画。工具栏窗口因此不再给阴影留边，只比本体大一圈描边。二级菜单（`Popup`）的阴影要落在主菜单上，仍画在原窗口里，打开期间那一圈仍接收点击。
- **贴近 Dock**：Dock 在底部时 `visibleFrame` 的下沿比看得见的 Dock 上边框高 1 point（在 Dock 图标 49、2 倍屏上量的），工具栏允许多放低 1 point；窗口边缘就是描边外沿，两者正好贴住，没有间隔。
- 工具栏悬停（自动隐藏用）只算本体，不算阴影。
- `msime_window_smoke` 逐点比对画面透明度与 `windowNumberAtPoint`，随 `scripts/verify-macos.sh` 执行。

## 查词与绘制性能（2026-12-26）

- **测量**：`bench_input_latency`（随 `BUILD_TESTING` 编译，不进 ctest）用假客户端打字，量按键到候选窗画完的时间。机器负载对结果影响很大，比较两个版本要交替运行。
- **日语查词**：以前每个键都用 `LIKE` 全表扫描 `japanese_lexicon`（编码大小写混用，走不了索引）。现在把整表载入内存二分查找（`engine/japanese/japanese_lexicon.*`），匹配、排序、条数上限不变，数据库文件变了才重读。
- **日语首次查询缺候选**：只读连接打不开缺少 `-shm` / `-wal` 的 WAL 数据库，改为读写方式打开。
- **屏幕工作区**：`NSScreen.visibleFrame` 每次都同步问 WindowServer，候选窗每显示一次取三四遍。`WorkAreaForPoint` 在主线程缓存最多 1 秒，屏幕参数、空间、前台 app 变化时立即作废。
- **阴影模糊**：按行推进以便向量化，跳过全零的颜色通道，输出逐字节不变。
- **模型目录**：逐键检查改为只 `stat` 已知目录，不再重新列目录。
- **试过但没有收益**：worker 与传输线程常驻高 QoS、候选窗改用软件光栅化。

## 真实应用测试与修复（2026-12-27）

- **工具**：`scripts/test-apps.py` 用临时数据目录启动待测构建，在各应用的独立实例里打字并读回结果；清单与规矩见 [release-testing.md](release-testing.md)，对应参考实现 #1886 的要求。
- **V 模式回车**：回车时前端直接上屏本地的原文，没有等服务端的算式结果，`V1+2*3` 回车得到原文。现在 V 模式的回车等服务端回复；算不出结果时由服务端回原文。参考实现的前端从代码看也把回车分到「上屏原文」，可能有同样的问题，未在 Windows 上验证。
- **成对标点的光标**：在目标位置插入空串不会移动 `NSTextView` 的光标，没有辅助功能权限时光标一直停在右括号后面。改为把目标前面那个字换成内容相同的预编辑再上屏，不需要权限。
- **差异**：Chromium、Firefox 等处理按键期间会攒着文字、丢掉预编辑的替换范围，不能这样移动光标，仍用合成方向键（要辅助功能权限）。没有权限时只上屏左半边，不补右半边，免得后面的文字落到括号外。
- **标点锁定**：从「始终英文标点」改回「跟随中英文状态」后，标点停在英文，要切一次中英文才恢复。现在解除锁定时立即恢复，与参考实现一致。
- **误切中英文**：Chromium 类应用把每个 Shift 事件送两遍，快打 `？！` 时重复的「按下」排在字符键后面，被当成单按 Shift 而切成英文。现在同一个键没松开时重复的「按下」、松开后 15 毫秒内的「按下」都不算新的单按。

## 英文混输与中文同帧（2026-12-30）

- 组页时在任务线程上同步查英文（`MixedCandidates::QueryEnglish`），与中文一起排好再显示。以前等混输线程交回来再合：简拼或没打完的输入正好是英文词时（小鹤双拼打 `ok`），整句猜测先显示一帧才隐藏；打 `git` 时上一键的 `github` 也多留一帧。横排时这一帧太宽，候选窗会闪出第二行。
- 混输线程仍会再查一次英文并合并，结果相同；emoji、符号、颜文字、日期仍是异步的。
- 按键到候选页发布的中位数增加约 0.2 毫秒。首页英文数大于 1 时用的查询较慢，两字母前缀约 3 毫秒。

## 豆包二遍识别默认开启（2026-12-30）

- 新装的 `voice_input.doubao_enable_nonstream` 改为 `true`，只对双向流式接口生效。该键列入 `KeepsPreviousDefaultOnUpgrade`；老配置里没有这个键时补成 `false`，升级用户行为不变。

## 液态玻璃皮肤（2027-01-01）

- 皮肤的 `candidate_window.backdrop` 新增 `liquid_glass`，随包皮肤 `liquid-glass`；只有 macOS 版支持。材质是自绘内容下面的 `NSGlassEffectView`，低于 macOS 26 时按亚克力画，打开「降低透明度」时用不透明底色。
- 候选窗和工具栏从不成为 key window，系统会把玻璃画成未激活的样子（没有折射和高光，染色无效），因此 `MsimeHostPanel` 覆盖未公开的 `_hasActiveAppearance`。小块玻璃还会随背后画面自动变暗，用未公开的 `set_adaptiveAppearance:` 固定。两处失效时只影响观感。
- 新装的 `appearance.candidate_skin` 改为 `liquid-glass`，列入 `KeepsPreviousDefaultOnUpgrade`；老配置里没有这个键时补成 `fluent`，升级用户的皮肤不变。皮肤目录缺失时照旧退回 `fluent`。

## 语音结果卡片的全文窗口（2027-01-02）

- 结果卡片正文仍是两行。放不下时，指针在文字上停 250 毫秒，卡片上方弹出 `VoiceResultPreview`（480 宽，最高 420），显示全部文字，可用滚轮、触控板和滚动条滚动；指针离开文字 1.5 秒后收起（停在卡片空白处也算），期间回到文字上或移进窗口就留着。参考实现没有这个窗口。

## 词库按需下载（2027-01-02）

- 安装包不再带五笔、英文、日语、注音词库。`msime.db` 的三张五笔表和 `english.db` 随包时是空表，日语、注音没有文件。设置的「词库」页新增「下载词库」，实现是 `server/src/settings/dictionary_packs.*`；对应的配置快照键是 `dictionary_packs`，消息是 `dictionaryPackDownload`、`dictionaryPackImport`、`dictionaryPackStatusRequest`。
- 词库包是 release `dictionaries-v1` 里的四个 `.gz`，按钉死的解压后大小和 SHA-256 校验。日语、注音原子落位；五笔、英文在一个事务里并入现有的库，再回放用户词库日志，删过的词不会回来。内容变了要换新标签并更新 `dictionary_packs.cpp`，不替换已发布的文件。
- 是否已安装只看词库内容。升级用户的词库原样保留；他们的 `english.db` 中译英只有三万多条，显示为可更新。
- 英文词库包并入了 `msime-seed-dicts` 的中译英释义，共九十多万条。
- 日语模型、英文拼写索引原来加载失败后不再重试，现在装好词库就能用，不必重启。

## 英文候选模式快打不丢键（2027-01-02）

- 英文候选在后台查，答复前候选页是空的，这时按空格、数字或标点，参考实现回 OutofRange，键被吞掉。现在 `EnsureCandidatePageForComposition` 先放上打的原文，与 Shift+Y 的占位一致。
