#include "window/caret_state_indicator.h"
#include "config/ime_config.h"
#include "defines/globals.h"
#include "skin/candidate_skin_catalog.h"
#include "utils/common_utils.h"
#include "utils/window_utils.h"
#include "window/small_windows.h"
#include "window/candidate_skin_palette.h"
#include "window/mac/window_platform_mac.h"

#include "msimeui/apple/AppleRef.h"
#include "msimeui/apple/CoreTextLayout.h"
#include "msimeui/apple/QuartzGraphics.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <optional>

namespace
{
constexpr UINT_PTR kHideTimer = 1;
constexpr UINT kHideDelayMs = 1500;
constexpr int kCaretGapDip = 6;
constexpr int kCaretLineHeightDip = 24;
constexpr int kFontSizeDip = 20;
// 与设计稿 `.caret-badge { border-radius: 7px }` 对齐。
constexpr float kCaretBadgeCornerRadiusDip = 7.0f;

struct PaletteCache
{
    std::string skinId;
    std::string textColor;
    bool light = false;
    std::string layout;
    uint64_t revision = 0;
    CandidateSkinPalette palette{};
    bool valid = false;
};

PaletteCache g_paletteCache;

// Mirrors CandidatePresenter::ApplySkin so the badge matches the candidate
// window. Called from Show only: Paint must stay free of disk I/O.
void RefreshPalette()
{
    const bool light = ResolveConfiguredTheme(GetConfiguredThemeCand()) == "light";
    const std::string skinId = GetConfiguredCandidateSkin();
    const std::string textColor = GetConfiguredCandidateTextColor();
    const std::string layout = GetConfiguredCandidateWindowLayout();
    const uint64_t revision = GetCandidateSkinReloadRevision();
    if (g_paletteCache.valid && g_paletteCache.skinId == skinId && g_paletteCache.textColor == textColor &&
        g_paletteCache.light == light && g_paletteCache.layout == layout && g_paletteCache.revision == revision)
        return;

    // 外部皮肤在当前布局/主题下不生效时不套用，与两个候选窗后端同一条判定；
    // 布局因此要进缓存键，切换布局后徽标才会跟着回退。
    const std::filesystem::path skinsRoot = std::filesystem::path(CommonUtils::get_ime_data_path_w()) / L"skins";
    std::optional<CandidateSkinCatalog::Package> package;
    if (!CandidateSkinCatalog::IsBuiltIn(skinId))
        package = CandidateSkinCatalog::LoadSupported(skinsRoot, skinId, layout, light ? "light" : "dark");
    const CandidateSkinCatalog::CandidateColors *packageColors =
        package ? &(light ? package->light : package->dark) : nullptr;
    const CandidateSkinCatalog::Package baseLook =
        CandidateSkinCatalog::ResolveBuiltInLook(skinsRoot, package ? package->base : skinId);
    const CandidateSkinPalette resolved = ResolveCandidateSkinPalette(baseLook, light, textColor, packageColors);
    // GDI cannot blend with what is behind the window, so a translucent skin
    // surface is flattened onto its opaque built-in base.
    const CandidateSkinPalette opaqueBase = ResolveCandidateSkinPalette(baseLook, light, textColor);
    g_paletteCache = {skinId, textColor, light,
                      layout, revision,  FlattenCandidateSkinPaletteForGdi(resolved, opaqueBase.surface),
                      true};
}

struct State
{
    FanyImeUi::CaretStateBadge badge;
    UINT dpi = 96;
};

State g_state;

int PixelSize(int dip, UINT dpi)
{
    return dip == 0 ? 0 : (std::max)(1, static_cast<int>(std::lround(dip * static_cast<double>(dpi) / 96.0)));
}

bool PositionWindow(HWND hwnd, POINT caret, bool topmost, bool show)
{
    const float scale = GetScaleForPoint(caret);
    g_state.dpi = static_cast<UINT>(std::lround((scale > 0.0f ? scale : 1.0f) * 96.0f));
    const int height = PixelSize(FanyImeUi::kCaretStateBadgeHeightDip, g_state.dpi);
    const int width = g_state.badge.HasModeSlot()
                          ? PixelSize(FanyImeUi::kCaretStatePunctuationSlotWidthDip, g_state.dpi) +
                                PixelSize(FanyImeUi::kCaretStatePunctuationModeGapDip, g_state.dpi) +
                                PixelSize(FanyImeUi::kCaretStatePunctuationModeSlotWidthDip, g_state.dpi)
                          : PixelSize(FanyImeUi::CaretStateBadgeWidthDip(g_state.badge), g_state.dpi);
    const int gap = PixelSize(kCaretGapDip, g_state.dpi);
    const int caretLineHeight = PixelSize(kCaretLineHeightDip, g_state.dpi);

    RECT work{};
    if (!WindowPlatform::ScreenAreasForPoint(caret, nullptr, &work))
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);

    const std::string &position = GetConfiguredCaretStateIndicatorPosition();
    const std::optional<int> y = FanyImeUi::CaretStateIndicatorPlacementY(
        FanyImeUi::IsBelowCaretPosition(position), caret.y, height, caretLineHeight, gap, work.top, work.bottom);
    if (!y)
        return false;
    const int preferredX = FanyImeUi::CaretStateIndicatorX(position, caret.x, width, gap);
    const int x = (std::max)(static_cast<int>(work.left), (std::min)(preferredX, static_cast<int>(work.right) - width));
    const UINT flags = SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : 0);
    // Slot the badge directly beneath the candidate host so an overlapping
    // candidate window always stays on top. Only when both share a z-band:
    // inserting after a window in the other band would move the badge across it.
    HWND insertAfter = topmost ? HWND_TOPMOST : HWND_TOP;
    const HWND candidate = ::global_hwnd;
    if (candidate && candidate != hwnd && IsWindow(candidate) &&
        ((GetWindowLongPtrW(candidate, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) == topmost)
        insertAfter = candidate;
    return SetWindowPos(hwnd, insertAfter, x, *y, width, height, flags) != FALSE;
}

using msimeui::apple::AppleRef;

QUARTZ_COLOR_F ColorFromColorRef(COLORREF color)
{
    return QUARTZ_COLOR_F{static_cast<float>(color & 0xFF) / 255.0f, static_cast<float>((color >> 8) & 0xFF) / 255.0f,
                          static_cast<float>((color >> 16) & 0xFF) / 255.0f, 1.0f};
}

// GDI 的 DrawTextW(DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX) 的对应物。
void DrawSlot(QuartzRenderTarget *target, CoreTextFormat *format, QuartzBrush *brush, const wchar_t *text, int length,
              RECT rect)
{
    const QUARTZ_RECT_F layout{static_cast<float>(rect.left), static_cast<float>(rect.top),
                               static_cast<float>(rect.right), static_cast<float>(rect.bottom)};
    target->DrawText(text, static_cast<UINT32>(length), format, &layout, brush);
}
} // namespace

namespace CaretStateIndicator
{
bool Show(HWND hwnd, const FanyImeUi::CaretStateBadge &badge, POINT caret, bool topmost)
{
    if (!hwnd || !IsWindow(hwnd) || badge.text.empty())
        return false;

    g_state.badge = badge;
    RefreshPalette();
    if (!PositionWindow(hwnd, caret, topmost, true))
    {
        Hide(hwnd);
        return false;
    }
    // Re-arming restarts the countdown when switches arrive in quick succession.
    SetTimer(hwnd, kHideTimer, kHideDelayMs, nullptr);
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

bool Reposition(HWND hwnd, POINT caret, bool topmost)
{
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || !PositionWindow(hwnd, caret, topmost, false))
        return false;
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

void Hide(HWND hwnd)
{
    if (!hwnd)
        return;
    KillTimer(hwnd, kHideTimer);
    ShowWindow(hwnd, SW_HIDE);
}

bool HandleTimer(HWND hwnd, WPARAM timerId)
{
    if (timerId != kHideTimer)
        return false;
    Hide(hwnd);
    return true;
}

void Paint(HWND hwnd)
{
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const CandidateSkinPalette palette =
        g_paletteCache.valid ? g_paletteCache.palette : ResolveCandidateSkinPalette("fluent", false, "auto");

    // macOS：GDI（FillRect / FrameRect / DrawTextW）换成 Quartz 窗口渲染目标；颜色仍先按 GDI 的方式压平成不透明色，
    // 与参考实现一致。工厂与文本格式跨帧复用，渲染目标每帧现建（只在 drawRect: 期间有效）。
    static AppleRef<QuartzFactory> factory;
    static AppleRef<CoreTextFactory> textFactory;
    static AppleRef<CoreTextFormat> textFormat;
    static UINT textFormatDpi = 0;
    if (!factory && FAILED(QuartzCreateFactory(QUARTZ_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())))
        return;
    if (!textFactory && FAILED(CoreTextCreateFactory(CORETEXT_FACTORY_TYPE_SHARED, __uuidof(CoreTextFactory),
                                                     reinterpret_cast<IUnknown **>(textFactory.GetAddressOf()))))
        return;
    if (!textFormat || textFormatDpi != g_state.dpi)
    {
        textFormat.Reset();
        if (FAILED(textFactory->CreateTextFormat(L"Microsoft YaHei UI", nullptr, CORETEXT_FONT_WEIGHT_NORMAL,
                                                 CORETEXT_FONT_STYLE_NORMAL, CORETEXT_FONT_STRETCH_NORMAL,
                                                 static_cast<FLOAT>(PixelSize(kFontSizeDip, g_state.dpi)), L"zh-cn",
                                                 textFormat.GetAddressOf())))
            return;
        textFormat->SetTextAlignment(CORETEXT_TEXT_ALIGNMENT_CENTER);
        textFormat->SetParagraphAlignment(CORETEXT_PARAGRAPH_ALIGNMENT_CENTER);
        textFormat->SetWordWrapping(CORETEXT_WORD_WRAPPING_NO_WRAP);
        textFormatDpi = g_state.dpi;
    }
    AppleRef<QuartzHwndRenderTarget> target;
    if (FAILED(factory->CreateHwndRenderTarget(
            Quartz::RenderTargetProperties(),
            Quartz::HwndRenderTargetProperties(hwnd, Quartz::SizeU(static_cast<UINT32>((std::max)(rc.right, LONG{1})),
                                                                   static_cast<UINT32>((std::max)(rc.bottom, LONG{1})))),
            target.GetAddressOf())))
        return;

    AppleRef<QuartzSolidColorBrush> background;
    AppleRef<QuartzSolidColorBrush> border;
    AppleRef<QuartzSolidColorBrush> text;
    target->CreateSolidColorBrush(ColorFromColorRef(FlattenCandidateColor(palette.surface, palette.surface)),
                                  background.GetAddressOf());
    target->CreateSolidColorBrush(ColorFromColorRef(FlattenCandidateColor(palette.border, palette.surface)),
                                  border.GetAddressOf());
    target->CreateSolidColorBrush(ColorFromColorRef(FlattenCandidateColor(palette.text, palette.surface)),
                                  text.GetAddressOf());
    if (!background || !border || !text)
        return;

    target->BeginDraw();
    target->Clear(Quartz::ColorF(0, 0.0f));
    const float width = static_cast<float>(rc.right);
    const float height = static_cast<float>(rc.bottom);
    const QUARTZ_RECT_F full{0.0f, 0.0f, width, height};
    target->FillRoundedRectangle(Quartz::RoundedRect(full, kCaretBadgeCornerRadiusDip, kCaretBadgeCornerRadiusDip),
                                 background.Get());
    // FrameRect：内侧 1 像素的边框，同样跟随 7 点外圆角。
    constexpr float kBorderInset = 0.5f;
    const QUARTZ_RECT_F frame{kBorderInset, kBorderInset, (std::max)(width - kBorderInset, kBorderInset),
                              (std::max)(height - kBorderInset, kBorderInset)};
    const float borderRadius = (std::max)(kCaretBadgeCornerRadiusDip - kBorderInset, 0.0f);
    target->DrawRoundedRectangle(Quartz::RoundedRect(frame, borderRadius, borderRadius), border.Get(), 1.0f);

    const FanyImeUi::CaretStateBadge &badge = g_state.badge;
    if (badge.HasModeSlot())
    {
        RECT modeRect = rc;
        modeRect.left =
            (std::max)(rc.left, rc.right - PixelSize(FanyImeUi::kCaretStatePunctuationModeSlotWidthDip, g_state.dpi));
        RECT textRect = rc;
        textRect.right =
            (std::max)(rc.left, modeRect.left - PixelSize(FanyImeUi::kCaretStatePunctuationModeGapDip, g_state.dpi));
        DrawSlot(target.Get(), textFormat.Get(), text.Get(), badge.text.c_str(), static_cast<int>(badge.text.size()),
                 textRect);
        DrawSlot(target.Get(), textFormat.Get(), text.Get(), &badge.mode, 1, modeRect);
    }
    else
    {
        DrawSlot(target.Get(), textFormat.Get(), text.Get(), badge.text.c_str(), static_cast<int>(badge.text.size()),
                 rc);
    }
    target->EndDraw();
}
} // namespace CaretStateIndicator
