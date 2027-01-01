#include "voice_result_preview.h"
#include "voice_result_palette.h"
#include "config/ime_config.h"

#include "msimeui/ScrollAxis.h"
#include "msimeui/apple/CoreTextLayout.h"
#include "msimeui/apple/QuartzGraphics.h"
#include "msimeui/mac/HostWindow.h"
#include <algorithm>
#include <cmath>

namespace
{
constexpr UINT_PTR kOpenTimerId = 1;
constexpr UINT_PTR kCloseTimerId = 2;
// 只是路过文字去点「复制全文」时不弹出。
constexpr UINT kOpenDelayMs = 250;
// 指针离开文字后（停在卡片的空白处也算）再留这么久，够移进全文窗口。
constexpr UINT kCloseDelayMs = 1500;

constexpr float kHorizontalPadding = 22.0f;
constexpr float kVerticalPadding = 18.0f;
constexpr float kCornerRadius = 16.0f;
constexpr float kFontSize = 13.5f;
constexpr float kLineStep = 22.41f;
constexpr float kBaseline = 18.5f;
constexpr float kMaxLayoutHeight = 1000000.0f;
// 和 TextBox、设置页一致：一格滚轮 100 DIP，触控板因此正好跟手。
constexpr float kWheelNotch = 100.0f;

constexpr float kScrollbarHitWidth = 16.0f;
constexpr float kScrollbarEdgeInset = 5.0f;
constexpr float kThumbWidth = 4.0f;
constexpr float kThumbHoverWidth = 6.0f;
constexpr float kThumbMinLength = 28.0f;

template <typename T> void safe_release(T **obj)
{
    if (*obj)
    {
        (*obj)->Release();
        *obj = nullptr;
    }
}

msimeui::ScrollExtent ExtentOf(float content, float height)
{
    return {content, height - 2.0f * kVerticalPadding};
}

msimeui::ScrollTrack TrackOf(float height)
{
    return {kVerticalPadding, height - 2.0f * kVerticalPadding, 0.0f, kThumbMinLength};
}
} // namespace

VoiceResultPreview::~VoiceResultPreview()
{
    hide();
    if (hwnd_)
    {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    release_render_target();
    safe_release(&text_format_);
    safe_release(&write_factory_);
    safe_release(&factory_);
}

void VoiceResultPreview::pointer_over_card(bool over_text, const std::wstring &text,
                                           const VoiceOverlayAnchor &anchor, const RECT &card)
{
    if (visible_)
    {
        if (over_text)
            cancel_close();
        else
            schedule_close();
        return;
    }
    if (!over_text)
    {
        cancel_open();
        return;
    }
    if (open_pending_ || !ensure_window())
        return;
    text_ = text;
    anchor_ = anchor;
    card_rect_ = card;
    open_pending_ = SetTimer(hwnd_, kOpenTimerId, kOpenDelayMs, nullptr) != 0;
}

void VoiceResultPreview::pointer_left_card()
{
    cancel_open();
    schedule_close();
}

void VoiceResultPreview::scroll_wheel(short delta)
{
    if (visible_)
        set_scroll_offset(scroll_offset_ + msimeui::WheelScrollDelta(delta, kWheelNotch));
}

void VoiceResultPreview::hide()
{
    cancel_open();
    cancel_close();
    if (dragging_thumb_ && GetCapture() == hwnd_)
        ReleaseCapture();
    dragging_thumb_ = false;
    tracking_mouse_ = false;
    scrollbar_hover_ = false;
    if (visible_)
    {
        visible_ = false;
        ShowWindow(hwnd_, SW_HIDE);
    }
    // 不在内存里多留一份识别结果。
    text_.clear();
    safe_release(&text_layout_);
    release_render_target();
}

bool VoiceResultPreview::ensure_window()
{
    if (hwnd_)
        return true;
    if (!factory_ && FAILED(QuartzCreateFactory(QUARTZ_FACTORY_TYPE_SINGLE_THREADED, &factory_)))
        return false;
    if (!write_factory_ && FAILED(CoreTextCreateFactory(CORETEXT_FACTORY_TYPE_SHARED, __uuidof(CoreTextFactory),
                                                        reinterpret_cast<IUnknown **>(&write_factory_))))
        return false;
    if (!text_format_)
    {
        if (FAILED(write_factory_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, CORETEXT_FONT_WEIGHT_NORMAL,
                                                    CORETEXT_FONT_STYLE_NORMAL, CORETEXT_FONT_STRETCH_NORMAL, kFontSize,
                                                    L"zh-cn", &text_format_)))
            return false;
        text_format_->SetTextAlignment(CORETEXT_TEXT_ALIGNMENT_LEADING);
        text_format_->SetParagraphAlignment(CORETEXT_PARAGRAPH_ALIGNMENT_NEAR);
        text_format_->SetWordWrapping(CORETEXT_WORD_WRAPPING_WRAP);
        text_format_->SetLineSpacing(CORETEXT_LINE_SPACING_METHOD_UNIFORM, kLineStep, kBaseline);
    }
    hwnd_ = msimeui::mac::CreateHostWindow(                                  //
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE, //
        L"", WS_POPUP, 0, 0, static_cast<int>(kVoiceResultPreviewWidthDip),
        static_cast<int>(kVoiceResultPreviewMinHeightDip), nullptr, VoiceResultPreview::wnd_proc, this);
    if (!hwnd_)
        return false;
    msimeui::mac::SetHostHasShadow(hwnd_, false);
    return true;
}

bool VoiceResultPreview::ensure_render_target()
{
    if (render_target_)
        return true;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    if (FAILED(factory_->CreateHwndRenderTarget(
            Quartz::RenderTargetProperties(
                QUARTZ_RENDER_TARGET_TYPE_DEFAULT,
                Quartz::PixelFormat(QUARTZ_FORMAT_UNKNOWN, QUARTZ_ALPHA_MODE_PREMULTIPLIED)),
            Quartz::HwndRenderTargetProperties(hwnd_, Quartz::SizeU(static_cast<UINT>(rc.right - rc.left),
                                                                    static_cast<UINT>(rc.bottom - rc.top))),
            &render_target_)))
        return false;

    ReloadImeConfigIfChanged();
    const VoiceResultPalette palette =
        VoiceResultPaletteFor(ResolveConfiguredTheme(GetConfiguredThemeVoice()) == "light");
    QUARTZ_COLOR_F thumb = palette.header;
    thumb.a = 0.65f;
    if (FAILED(render_target_->CreateSolidColorBrush(palette.panel, &panel_brush_)) ||
        FAILED(render_target_->CreateSolidColorBrush(palette.border, &border_brush_)) ||
        FAILED(render_target_->CreateSolidColorBrush(palette.text, &text_brush_)) ||
        FAILED(render_target_->CreateSolidColorBrush(thumb, &thumb_brush_)))
    {
        release_render_target();
        return false;
    }
    // 坐标单位是 point，渲染目标按物理像素出图（见 VoiceResultCard::update_dpi_scale）。
    const float dpi = static_cast<float>(kVoiceOverlayDefaultDpi) * scale_ *
                      static_cast<float>(msimeui::mac::HostBackingScale(hwnd_));
    render_target_->SetDpi(dpi, dpi);
    return true;
}

void VoiceResultPreview::release_render_target()
{
    safe_release(&thumb_brush_);
    safe_release(&text_brush_);
    safe_release(&border_brush_);
    safe_release(&panel_brush_);
    safe_release(&render_target_);
}

void VoiceResultPreview::open()
{
    cancel_open();
    if (visible_ || text_.empty() || !hwnd_)
        return;

    scale_ = anchor_.scale();
    const float text_width =
        static_cast<float>(VoiceResultPreviewWidth(anchor_)) / scale_ - 2.0f * kHorizontalPadding;
    safe_release(&text_layout_);
    CORETEXT_TEXT_METRICS metrics{};
    if (text_width <= 0.0f ||
        FAILED(write_factory_->CreateTextLayout(text_.c_str(), static_cast<UINT32>(text_.size()), text_format_,
                                                text_width, kMaxLayoutHeight, &text_layout_)) ||
        FAILED(text_layout_->GetMetrics(&metrics)))
        return;

    content_height_ = std::ceil(metrics.height);
    const RECT rect = VoiceResultPreviewRect(
        anchor_, card_rect_, static_cast<int>(std::ceil((content_height_ + 2.0f * kVerticalPadding) * scale_)));
    if (rect.right <= rect.left || rect.bottom <= rect.top)
        return;
    width_ = static_cast<float>(rect.right - rect.left) / scale_;
    height_ = static_cast<float>(rect.bottom - rect.top) / scale_;
    scroll_offset_ = 0.0f;

    release_render_target(); // 主题、屏幕可能变了。
    SetWindowPos(hwnd_, HWND_TOPMOST, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOACTIVATE);
    visible_ = true;
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void VoiceResultPreview::schedule_close()
{
    // 从离开文字那一刻算起，之后在空白处移动不重新计时。
    if (visible_ && !dragging_thumb_ && !close_pending_)
        close_pending_ = SetTimer(hwnd_, kCloseTimerId, kCloseDelayMs, nullptr) != 0;
}

void VoiceResultPreview::cancel_close()
{
    if (hwnd_ && close_pending_)
        KillTimer(hwnd_, kCloseTimerId);
    close_pending_ = false;
}

void VoiceResultPreview::cancel_open()
{
    if (hwnd_ && open_pending_)
        KillTimer(hwnd_, kOpenTimerId);
    open_pending_ = false;
}

void VoiceResultPreview::set_scroll_offset(float offset)
{
    const float clamped = msimeui::ClampScrollOffset(offset, ExtentOf(content_height_, height_));
    if (clamped == scroll_offset_)
        return;
    scroll_offset_ = clamped;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void VoiceResultPreview::set_scrollbar_hover(bool hover)
{
    if (hover == scrollbar_hover_)
        return;
    scrollbar_hover_ = hover;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

bool VoiceResultPreview::over_scrollbar(float x) const
{
    return x >= width_ - kScrollbarHitWidth && msimeui::CanScroll(ExtentOf(content_height_, height_));
}

LRESULT CALLBACK VoiceResultPreview::wnd_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    auto *self = reinterpret_cast<VoiceResultPreview *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    // 创建期间 hwnd_ 还没有值，这些消息交给默认处理。
    if (!self || self->hwnd_ != hwnd)
        return DefWindowProcW(hwnd, message, wParam, lParam);
    return self->handle_message(message, wParam, lParam);
}

LRESULT VoiceResultPreview::handle_message(UINT message, WPARAM wParam, LPARAM lParam)
{
    const float x = static_cast<float>(GET_X_LPARAM(lParam)) / scale_;
    const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / scale_;
    switch (message)
    {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        draw();
        return 0;
    case WM_SIZE:
        if (render_target_ && LOWORD(lParam) > 0 && HIWORD(lParam) > 0)
            render_target_->Resize(Quartz::SizeU(LOWORD(lParam), HIWORD(lParam)));
        return 0;
    case WM_DPICHANGED:
    case WM_THEMECHANGED:
    case WM_SETTINGCHANGE:
        release_render_target();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
        if (!visible_)
            return 0;
        cancel_close();
        if (!tracking_mouse_)
        {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd_;
            tracking_mouse_ = TrackMouseEvent(&track) != 0;
        }
        if (dragging_thumb_)
            set_scroll_offset(
                msimeui::DragThumb(ExtentOf(content_height_, height_), TrackOf(height_), thumb_grip_, y));
        else
            set_scrollbar_hover(over_scrollbar(x));
        return 0;
    case WM_MOUSELEAVE:
        tracking_mouse_ = false;
        if (!dragging_thumb_)
            set_scrollbar_hover(false);
        schedule_close();
        return 0;
    case WM_LBUTTONDOWN:
        if (visible_ && over_scrollbar(x))
        {
            const msimeui::ThumbGrab grab =
                msimeui::PressScrollbar(ExtentOf(content_height_, height_), TrackOf(height_), scroll_offset_, y);
            thumb_grip_ = grab.grip;
            dragging_thumb_ = true;
            SetCapture(hwnd_);
            set_scroll_offset(grab.offset);
        }
        return 0;
    case WM_LBUTTONUP:
        if (dragging_thumb_)
        {
            dragging_thumb_ = false;
            ReleaseCapture();
            const bool inside = x >= 0.0f && x < width_ && y >= 0.0f && y < height_;
            set_scrollbar_hover(inside && over_scrollbar(x));
            if (!inside)
                schedule_close();
        }
        return 0;
    case WM_CAPTURECHANGED:
        dragging_thumb_ = false;
        return 0;
    case WM_MOUSEWHEEL:
        scroll_wheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    case WM_TIMER:
        if (wParam == kOpenTimerId)
            open();
        else if (wParam == kCloseTimerId)
            hide();
        return 0;
    default:
        return DefWindowProcW(hwnd_, message, wParam, lParam);
    }
}

void VoiceResultPreview::draw()
{
    if (!visible_ || !text_layout_ || !ensure_render_target())
        return;

    render_target_->BeginDraw();
    render_target_->SetTransform(Quartz::Matrix3x2F::Identity());
    render_target_->Clear(Quartz::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    const QUARTZ_ROUNDED_RECT panel = Quartz::RoundedRect(
        Quartz::RectF(0.75f, 0.75f, width_ - 0.75f, height_ - 0.75f), kCornerRadius, kCornerRadius);
    render_target_->FillRoundedRectangle(panel, panel_brush_);
    render_target_->DrawRoundedRectangle(panel, border_brush_, 1.0f);

    render_target_->PushAxisAlignedClip(
        Quartz::RectF(kHorizontalPadding, kVerticalPadding, width_ - kHorizontalPadding, height_ - kVerticalPadding),
        QUARTZ_ANTIALIAS_MODE_PER_PRIMITIVE);
    render_target_->DrawTextLayout(Quartz::Point2F(kHorizontalPadding, kVerticalPadding - scroll_offset_), text_layout_,
                                   text_brush_);
    render_target_->PopAxisAlignedClip();

    const msimeui::ScrollExtent extent = ExtentOf(content_height_, height_);
    if (msimeui::CanScroll(extent))
    {
        const msimeui::ThumbSpan thumb = msimeui::ThumbAt(extent, TrackOf(height_), scroll_offset_);
        const float thumb_width = (scrollbar_hover_ || dragging_thumb_) ? kThumbHoverWidth : kThumbWidth;
        const float right = width_ - kScrollbarEdgeInset;
        render_target_->FillRoundedRectangle(
            Quartz::RoundedRect(Quartz::RectF(right - thumb_width, thumb.start, right, thumb.start + thumb.length),
                                thumb_width * 0.5f, thumb_width * 0.5f),
            thumb_brush_);
    }

    if (render_target_->EndDraw() == QUARTZERR_RECREATE_TARGET)
        release_render_target();
}
