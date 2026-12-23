#include "tests/includes/test_framework.h"
#include "tests/includes/mac_test_support.h"

#include "src/tsf/TextLayout.h"

#include "msimeui/apple/AppleRef.h"

#include <cwchar>

namespace
{
class LayoutFixture
{
  public:
    LayoutFixture()
    {
        REQUIRE(SUCCEEDED(CoreTextCreateFactory(CORETEXT_FACTORY_TYPE_SHARED, __uuidof(CoreTextFactory),
                                              reinterpret_cast<IUnknown **>(factory.GetAddressOf()))));
        REQUIRE(layout.Initialize(factory.Get()));
    }

    void LayOut(const wchar_t *text)
    {
        LOGFONT font = {};
        font.lfHeight = -18;
        std::wcscpy(font.lfFaceName, L"Microsoft YaHei");
        REQUIRE(layout.Layout(text, static_cast<UINT>(wcslen(text)), &font, 400.0f, 200.0f, 96.0f, 96.0f, 10.0f, 6.0f,
                              10.0f, 6.0f, FALSE));
    }

    RECT Caret(UINT pos)
    {
        RECT rc = {};
        REQUIRE(layout.RectFromCharPos(pos, &rc));
        return rc;
    }

    msimeui::apple::AppleRef<CoreTextFactory> factory;
    CTextLayout layout;
};
} // namespace

// The caret after a trailing newline belongs to the empty line the newline opened. It used to
// fall through to the "past the last line" fallback and land one line lower than the text.
TEST_CASE(text_layout_caret_after_trailing_newline_stays_on_the_new_line)
{
    LayoutFixture fixture;
    fixture.LayOut(L"AB\nC");
    const RECT textLine = fixture.Caret(3);

    fixture.LayOut(L"AB\n");
    const RECT emptyLine = fixture.Caret(3);

    REQUIRE(emptyLine.top == textLine.top);
    REQUIRE(emptyLine.bottom == textLine.bottom);
}

// Same for an empty line in the middle of the text.
TEST_CASE(text_layout_caret_on_an_empty_line_between_lines)
{
    LayoutFixture fixture;
    fixture.LayOut(L"AB\nC");
    const RECT secondLine = fixture.Caret(3);

    fixture.LayOut(L"AB\n\nC");
    const RECT emptyLine = fixture.Caret(3);

    REQUIRE(emptyLine.top == secondLine.top);
    REQUIRE(emptyLine.bottom == secondLine.bottom);
}

// 回退字体的行度量不能改变候选行的基线和行高（数学字母 𝕏 回落到 STIXTwoMath 时曾因此偏上）。
TEST_CASE(fallback_glyph_keeps_primary_font_line_metrics)
{
    msimeui::apple::AppleRef<CoreTextFactory> factory;
    REQUIRE(SUCCEEDED(CoreTextCreateFactory(CORETEXT_FACTORY_TYPE_SHARED, __uuidof(CoreTextFactory),
                                          reinterpret_cast<IUnknown **>(factory.GetAddressOf()))));
    msimeui::apple::AppleRef<CoreTextFormat> format;
    REQUIRE(SUCCEEDED(factory->CreateTextFormat(L"Segoe UI", nullptr, CORETEXT_FONT_WEIGHT_NORMAL,
                                                CORETEXT_FONT_STYLE_NORMAL, CORETEXT_FONT_STRETCH_NORMAL, 16.0f, L"",
                                                format.GetAddressOf())));
    format->SetParagraphAlignment(CORETEXT_PARAGRAPH_ALIGNMENT_CENTER);
    const auto metricsFor = [&](const wchar_t *text) {
        msimeui::apple::AppleRef<CoreTextLayout> layout;
        REQUIRE(SUCCEEDED(factory->CreateTextLayout(text, static_cast<UINT32>(std::wcslen(text)), format.Get(), 100.0f,
                                                    100.0f, layout.GetAddressOf())));
        CORETEXT_LINE_METRICS metrics = {};
        UINT32 count = 0;
        REQUIRE(SUCCEEDED(layout->GetLineMetrics(&metrics, 1, &count)));
        REQUIRE(count >= 1);
        return metrics;
    };
    const CORETEXT_LINE_METRICS latin = metricsFor(L"X");
    const CORETEXT_LINE_METRICS fallback = metricsFor(L"\U0001D54F");
    REQUIRE_NEAR(fallback.baseline, latin.baseline);
    REQUIRE_NEAR(fallback.height, latin.height);
}
