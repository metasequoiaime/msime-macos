#pragma once

#include "voice_overlay_layout.h"

#include <windows.h>
#include <string>

// 语音结果卡片的全文窗口。卡片正文只有两行，放不下时指针在文字上停一下，就在卡片上方弹出这个更大的窗口，
// 完整显示识别结果；超过最大高度时可以用滚轮、触控板或滚动条滚动。指针离开文字（停在卡片的空白处也算）
// 1.5 秒后收起，期间回到文字上或移进窗口就留着。窗口不抢焦点，第一次弹出时才创建。
//
// 所有成员只在 UI 线程调用。
class VoiceResultPreview
{
  public:
    VoiceResultPreview() = default;
    ~VoiceResultPreview();

    VoiceResultPreview(const VoiceResultPreview &) = delete;
    VoiceResultPreview &operator=(const VoiceResultPreview &) = delete;

    // 指针在卡片上移动。over_text：正停在放不下的文字上，空白处不算。card 是卡片的屏幕矩形。
    void pointer_over_card(bool over_text, const std::wstring &text, const VoiceOverlayAnchor &anchor,
                           const RECT &card);
    void pointer_left_card();
    void scroll_wheel(short delta);
    void hide();
    bool visible() const
    {
        return visible_;
    }

  private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT handle_message(UINT message, WPARAM wParam, LPARAM lParam);

    bool ensure_window();
    bool ensure_render_target();
    void release_render_target();
    void open();
    void schedule_close();
    void cancel_close();
    void cancel_open();
    void set_scroll_offset(float offset);
    void set_scrollbar_hover(bool hover);
    bool over_scrollbar(float x) const;
    void draw();

    HWND hwnd_ = nullptr;
    struct QuartzFactory *factory_ = nullptr;
    struct QuartzHwndRenderTarget *render_target_ = nullptr;
    struct QuartzSolidColorBrush *panel_brush_ = nullptr;
    struct QuartzSolidColorBrush *border_brush_ = nullptr;
    struct QuartzSolidColorBrush *text_brush_ = nullptr;
    struct QuartzSolidColorBrush *thumb_brush_ = nullptr;
    struct CoreTextFactory *write_factory_ = nullptr;
    struct CoreTextFormat *text_format_ = nullptr;
    struct CoreTextLayout *text_layout_ = nullptr;

    // 等待弹出时记下的内容和位置。
    std::wstring text_;
    VoiceOverlayAnchor anchor_;
    RECT card_rect_{};

    float scale_ = 1.0f;
    float width_ = 0.0f;
    float height_ = 0.0f;
    float content_height_ = 0.0f;
    float scroll_offset_ = 0.0f;
    float thumb_grip_ = 0.0f;
    bool visible_ = false;
    bool open_pending_ = false;
    bool close_pending_ = false;
    bool tracking_mouse_ = false;
    bool dragging_thumb_ = false;
    bool scrollbar_hover_ = false;
};
