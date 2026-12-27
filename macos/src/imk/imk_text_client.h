#pragma once

// TextClient 的 IMK 实现：把前端对「宿主文档」的读写落到 IMKTextInput 客户端上。只给 .mm 引用。
#import <InputMethodKit/InputMethodKit.h>

#include "core/text_client.h"

class ImkTextClient final : public TextClient
{
  public:
    ImkTextClient(IMKInputController *controller, id client);

    // IMK 每次回调都带一个 sender（就是当前的客户端），以它为准。
    void SetSender(id client);
    id Sender() const
    {
        return client_;
    }

    void SetMarkedText(const std::wstring &text, std::size_t caret) override;
    void SetMarkedTextWithClause(const std::wstring &text, std::size_t caret, std::size_t clauseStart,
                                 std::size_t clauseLength) override;
    void InsertText(const std::wstring &text) override;
    void ClearMarkedText() override;
    bool CaretAnchor(int point[2]) override;
    std::wstring TextBeforeCaret(std::size_t count) override;
    std::wstring TextAfterCaret(std::size_t count) override;
    bool ReadTextBesideCaret(bool before, std::size_t count, std::wstring &text) override;
    bool ReplaceTextBeforeCaret(std::size_t count, const std::wstring &replacement) override;
    bool CanRewriteWithoutDocumentReadback() override;
    bool DeleteForward();
    bool CanMoveCaret() override;
    bool MoveCaret(int delta) override;
    bool MoveCaretNow(int delta) override;
    std::string BundleIdentifier() override;
    std::string ApplicationName() override;

  private:
    struct CaretMove
    {
        NSUInteger target;
        NSString *anchor; // 目标前面的那个字
    };
    bool PlanCaretMove(int delta, CaretMove &move);
    static bool ApplyCaretMove(id client, const CaretMove &move);
    bool AppliesEditsImmediately();

    __weak IMKInputController *controller_;
    id client_;
};
