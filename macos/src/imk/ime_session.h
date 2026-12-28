#pragma once

// IMK 控制器（ObjC++）与前端 TextService（C++，带 Win32 风格的过渡类型）之间的接缝。这个头不含
// Windows.h，可以放心地在 .mm 里引用。
#include <functional>
#include <memory>

#include "core/text_client.h"
#include "imk/raw_key_event.h"

class ImkSession
{
  public:
    static std::unique_ptr<ImkSession> Create(TextClient *client);
    // input.ime_mode_scope = "global"
    static bool ImeModeScopeIsGlobal();
    // 系统选中的输入源不再是本输入法。与 TerminalDeactivate 不同，不需要还有控制器活着。
    static void NotifyInputMethodDeselected();
    virtual ~ImkSession() = default;

    virtual void SetClient(TextClient *client) = 0;
    virtual void Activate() = 0;
    virtual void Deactivate() = 0;
    virtual void TerminalDeactivate() = 0;
    virtual void CommitComposition() = 0;
    // 返回 true 表示吃掉。
    virtual bool HandleEvent(const RawKeyEvent &event) = 0;

    virtual bool IsImeOpen() const = 0;
    virtual bool IsPunctuationChinese() const = 0;
    virtual bool IsFullWidth() const = 0;
    virtual bool IsComposing() const = 0;
    virtual void SetImeOpen(bool open) = 0;
    virtual void TogglePunctuation() = 0;
    virtual void ToggleFullWidth() = 0;
    virtual void SetStatusObserver(std::function<void()> observer) = 0;
};
