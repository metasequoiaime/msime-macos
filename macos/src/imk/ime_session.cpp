// ImkSession 的实现：把 IMK 的事件交给前端 TextService。
#include "imk/ime_session.h"

#include "config/ime_config.h"
#include "core/text_service.h"
#include "imk/key_translation.h"
#include "ipc/event_listener.h"

namespace
{
class TextServiceSession final : public ImkSession
{
  public:
    explicit TextServiceSession(TextClient *client) : service_(client)
    {
    }

    void SetClient(TextClient *client) override
    {
        service_.SetClient(client);
    }
    void Activate() override
    {
        service_.Activate();
    }
    void Deactivate() override
    {
        service_.Deactivate();
    }
    void TerminalDeactivate() override
    {
        service_.TerminalDeactivate();
    }
    void CommitComposition() override
    {
        service_.CommitComposition();
    }
    bool HandleEvent(const RawKeyEvent &event) override
    {
        KeyInput input;
        if (!TranslateRawKeyEvent(event, &input))
        {
            return false;
        }
        return service_.HandleKey(input);
    }
    bool IsImeOpen() const override
    {
        return service_.IsImeOpen();
    }
    bool IsPunctuationChinese() const override
    {
        return service_.IsPunctuationChinese();
    }
    bool IsFullWidth() const override
    {
        return service_.IsFullWidth();
    }
    bool IsComposing() const override
    {
        return service_.IsComposing();
    }
    void SetImeOpen(bool open) override
    {
        service_.SetImeOpenFromExternal(open);
    }
    void TogglePunctuation() override
    {
        service_.TogglePunctuationFromExternal();
    }
    void ToggleFullWidth() override
    {
        service_.ToggleDoubleSingleByteFromExternal();
    }
    void SetStatusObserver(std::function<void()> observer) override
    {
        service_.SetStatusObserver(std::move(observer));
    }

  private:
    TextService service_;
};
} // namespace

std::unique_ptr<ImkSession> ImkSession::Create(TextClient *client)
{
    return std::make_unique<TextServiceSession>(client);
}

void ImkSession::NotifyInputMethodDeselected()
{
    FanyNamedPipe::NotifyInputMethodDeselected();
}

bool ImkSession::ImeModeScopeIsGlobal()
{
    return IsConfiguredImeModeScopeGlobal();
}
