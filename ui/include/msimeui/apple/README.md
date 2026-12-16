# msimeui/apple：Quartz / CoreText / ImageIO 图形层

msimeui 在 macOS 上的 2D 绘图、文字排版、图片解码接口。接口形状、方法名、参数语义与参考实现
（msime-windows）所用的那套 Windows 图形接口一致，所以控件与各界面模块（候选窗、悬浮工具栏、托盘菜单、
设置窗口、表情面板……）的绘制代码可以逐行对照搬过来；但名字全部是 Apple 图形栈的名字，底层真正由
CoreGraphics（Quartz 2D）、CoreText、ImageIO 实现（`ui/src/apple/`）。

| 头文件 | 底层 | 内容 |
|---|---|---|
| `QuartzGraphics.h` | CoreGraphics | 渲染目标 / 设备上下文、画刷、几何、笔触、图层、位图、高斯模糊效果、SVG 文档，`Quartz::` 辅助函数 |
| `CoreTextLayout.h` | CoreText | 工厂、字体集合 / 族 / 字体、文本格式、文本布局、内联对象、字体回退 |
| `ImageIODecoding.h` | ImageIO | 解码器、帧、格式转换、缩放、裁剪、位图、流、PNG/JPEG 编码、GIF 元数据 |
| `AppleRef.h` | — | 引用计数基础：`IUnknown` 风格接口、`__uuidof` / `IID_PPV_ARGS`、`msimeui::apple::AppleRef<T>`、`IStream`、`SHCreateMemStream`、`PROPVARIANT`、`CoCreateInstance` |

## 从参考实现搬代码

先跑 `scripts/apple-graphics-rename.py <文件>...`（幂等，`--check` 只报告），它按下表机械改名，再处理剩下的平台差异：

| 参考实现 | msimeui/apple |
|---|---|
| `#include <d2d1*.h>`、`<d2d1helper.h>`、`<d2d1effects.h>`、`<d2d1svg.h>`、`<dcommon.h>` | `#include "msimeui/apple/QuartzGraphics.h"` |
| `#include <dwrite*.h>` | `#include "msimeui/apple/CoreTextLayout.h"` |
| `#include <wincodec.h>` | `#include "msimeui/apple/ImageIODecoding.h"` |
| `#include <wrl/client.h>`、`<shlwapi.h>`、`<objbase.h>`、`<unknwn.h>`、`<propidl.h>` | `#include "msimeui/apple/AppleRef.h"` |
| `#include <d3d11.h>`、`<dcomp.h>`、`<dxgi*.h>` | 删除（没有对应物） |
| `ID2D1Xxx` | `QuartzXxx`（`QuartzRenderTarget`、`QuartzDeviceContext`、`QuartzSolidColorBrush`、`QuartzPathGeometry`、`QuartzGeometrySink`、`QuartzBitmap`、`QuartzLayer`、`QuartzStrokeStyle`、`QuartzSvgDocument` …） |
| `D2D1_XXX`、`D2D_XXX` | `QUARTZ_XXX`（`QUARTZ_COLOR_F`、`QUARTZ_RECT_F`、`QUARTZ_POINT_2F`、`QUARTZ_ROUNDED_RECT`、`QUARTZ_MATRIX_3X2_F`、`QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE` …） |
| `D2D1::` | `Quartz::`（`Quartz::ColorF`、`Quartz::RectF`、`Quartz::Point2F`、`Quartz::RoundedRect`、`Quartz::Matrix3x2F` …） |
| `D2DERR_XXX`、`DXGI_ERROR_XXX` | `QUARTZERR_XXX` |
| `DXGI_FORMAT`、`DXGI_FORMAT_XXX` | `QUARTZ_FORMAT`、`QUARTZ_FORMAT_XXX` |
| `D2D1CreateFactory`、`CLSID_D2D1Xxx` | `QuartzCreateFactory`、`CLSID_QuartzXxx` |
| `IDWriteTextXxx` / `IDWriteXxx` | `CoreTextXxx`（`CoreTextFactory`、`CoreTextFormat`、`CoreTextLayout`、`CoreTextFontCollection` …） |
| `DWRITE_XXX` | `CORETEXT_XXX` |
| `DWriteCreateFactory` | `CoreTextCreateFactory` |
| `IWICXxx`、`WICXxx` | `ImageIOXxx`（`ImageIOImagingFactory`、`ImageIOBitmapDecoder`、`ImageIODecodeMetadataCacheOnLoad` …） |
| `GUID_WICPixelFormatXxx`、`GUID_ContainerFormatXxx`、`CLSID_WICImagingFactory*` | `ImageIOPixelFormatXxx`、`ImageIOContainerFormatXxx`、`CLSID_ImageIOImagingFactory` |
| `WINCODEC_ERR_XXX` | `IMAGEIO_ERR_XXX` |
| `Microsoft::WRL::ComPtr`、`ComPtr` | `msimeui::apple::AppleRef`、`AppleRef` |
| 方法 `GetDWriteFactory`（DeviceResources）、`CreateBitmapFromWicBitmap` | `GetCoreTextFactory`、`CreateBitmapFromImageIOBitmap` |

其余方法名不变（`FillRoundedRectangle`、`DrawTextLayout`、`HitTestTextPosition`、`CreateDecoderFromFilename`……）。

## 与参考实现的差异

- 窗口渲染目标（`QuartzHwndRenderTarget`，`CreateHwndRenderTarget`）只能画在 msimeui 的宿主窗口上，并且只在该窗口的
  `WM_PAINT` 期间真正出图（AppKit 在 `drawRect:` 里给出 CGContext）；其余时间的绘制被丢弃。
- 窗口渲染目标的 DPI 是 96 × backing scale（Retina 上 192），`msimeui::Window::GetDpi()` 仍是 96：DIP 就是 point，
  按 DPI 做像素对齐的代码因此对齐到物理像素。
- 文字抗锯齿只有开 / 关（macOS 没有 ClearType）；`QUARTZ_TEXT_ANTIALIAS_MODE_ALIASED` 关闭。
- 效果只有 `CLSID_QuartzGaussianBlur`。路径布尔运算（`CombineWithGeometry`）在 macOS 14+ 用 CoreGraphics 的
  布尔运算，macOS 13 上 EXCLUDE / XOR 用两条路径加奇偶填充近似（一个形状包含另一个时结果相同）。
- 自定义文字渲染器（`CoreTextLayout::Draw`）不支持；内联对象只占位不绘制。
- 字体：Windows 字体名映射到 macOS 字体（见 `CoreTextLayout.h` 开头）；图标字体 "Segoe Fluent Icons" /
  "Segoe MDL2 Assets" 是虚拟字体，常用码位用 SF Symbols 画，输入法专用码位（中/英/半/全/标点/简/繁）报告缺字，
  调用方按参考实现的逻辑退回文字标签。
- 文本位置按 `wchar_t`（码点）计。
