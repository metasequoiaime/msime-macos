// Stand-in for wave_overlay.cpp / voice_result_card.cpp while ui/compat has no D2D/DWrite
// (selected by MSIME_VOICE_OVERLAYS=OFF in server/cmake/voice.cmake). Same public interface and
// threading contract as the reference classes:
//  * WaveOverlay keeps its state but draws nothing (no recording bar on screen).
//  * VoiceResultCard keeps the reference model (session fencing, dismiss rules) and, instead of
//    painting the card, puts the result on the general pasteboard and posts a notice, so a
//    recognition without an editable target is never lost.
#include "voice-input/wave_overlay.h"
#include "voice-input/voice_result_card.h"
#include "voice-input/mac/voice_platform_mac.h"

WaveOverlay::WaveOverlay() = default;
WaveOverlay::~WaveOverlay() = default;

bool WaveOverlay::init(HINSTANCE instance, std::function<void(Action)> action_handler)
{
    instance_ = instance;
    action_handler_ = std::move(action_handler);
    return true;
}

void WaveOverlay::shutdown()
{
    action_handler_ = {};
    visibility_requested_ = false;
}

void WaveOverlay::show()
{
    visibility_requested_ = true;
}

void WaveOverlay::hide()
{
    visibility_requested_ = false;
}

void WaveOverlay::set_anchor(const VoiceOverlayAnchor &anchor)
{
    std::lock_guard<std::mutex> lock(anchor_mutex_);
    anchor_ = anchor;
}

void WaveOverlay::set_listening(bool listening)
{
    listening_ = listening;
}

void WaveOverlay::set_input_level(float level)
{
    input_level_ = level;
}

void WaveOverlay::set_transcript(const std::wstring &text)
{
    std::lock_guard<std::mutex> lock(transcript_mutex_);
    transcript_ = text;
}

void WaveOverlay::set_show_transcript(bool show)
{
    show_transcript_ = show;
}

void WaveOverlay::set_compact_status(CompactStatus status)
{
    compact_status_ = status;
}

void WaveOverlay::set_actions_visible(bool visible)
{
    actions_visible_ = visible;
}

VoiceResultCard::VoiceResultCard() = default;
VoiceResultCard::~VoiceResultCard() = default;

bool VoiceResultCard::init(HINSTANCE instance)
{
    instance_ = instance;
    return true;
}

void VoiceResultCard::shutdown()
{
    model_.close();
}

void VoiceResultCard::set_anchor(const VoiceOverlayAnchor &anchor)
{
    std::lock_guard<std::mutex> lock(anchor_mutex_);
    anchor_ = anchor;
}

void VoiceResultCard::reset(std::uint64_t session)
{
    model_.reset(session);
}

void VoiceResultCard::show(std::uint64_t session, const std::wstring &text)
{
    if (!model_.show(session, text))
        return;
    const bool copied = VoiceInput::Platform::CopyTextToPasteboard(text);
    const std::wstring preview = text.size() > 60 ? text.substr(0, 60) + L"…" : text;
    VoiceInput::Platform::ShowNotice(
        (copied ? L"没有可输入的文本框，识别结果已复制到剪贴板：\n" : L"没有可输入的文本框，识别结果：\n") + preview, false);
    model_.close();
}

void VoiceResultCard::close()
{
    model_.close();
}
