#include "tests/includes/test_framework.h"
#include "tests/includes/mac_test_support.h"

#include "msimeui/Layout.h"
#include "msimeui/Window.h"

#include <memory>

using namespace msimeui;

namespace
{
class FocusProbe : public Visual
{
  public:
    SizeF Measure(const SizeF &) override
    {
        return {80.0f, 30.0f};
    }

    void Arrange(const RectF &rect) override
    {
        bounds_ = rect;
    }

    bool IsFocusable() const override
    {
        return true;
    }

    void Render(DeviceResources &) override
    {
    }

    void OnFocusChanged(bool focused) override
    {
        if (!focused)
            ++blurCount;
    }

    bool OnChar(wchar_t, LPARAM) override
    {
        ++charCount;
        return true;
    }

    int blurCount = 0;
    int charCount = 0;
};

// Searchable menus claim mouse presses here without taking the search field's keyboard focus.
class MouseOnlyProbe : public FocusProbe
{
  public:
    bool IsFocusable() const override
    {
        return false;
    }

    Visual *FindFocusableAt(const PointF &point) override
    {
        return HitTest(point) ? this : nullptr;
    }
};


class RemovingPanel : public Panel
{
  public:
    SizeF Measure(const SizeF &size) override
    {
        SizeF result{};
        for (const auto &child : children_)
            result = child->MeasureInLayout(size);
        return result;
    }
    void Arrange(const RectF &rect) override
    {
        bounds_ = rect;
        for (const auto &child : children_)
            child->ArrangeInLayout(rect);
    }
    void Render(DeviceResources &) override
    {
    }
    void DropChild(Visual *visual)
    {
        for (auto it = children_.begin(); it != children_.end(); ++it)
        {
            if (it->get() == visual)
            {
                const std::shared_ptr<Visual> child = std::move(*it);
                children_.erase(it);
                ReleaseChild(child);
                return;
            }
        }
    }
};

class FocusTestWindow : public Window
{
  public:
    FocusTestWindow() : Window(L"window-focus-test", L"", 200, 100)
    {
        REQUIRE(AdoptExistingHwnd(test::CreateHiddenHostWindow(200, 100)));
    }

    ~FocusTestWindow()
    {
        DestroyWindow(GetHandle());
    }
};

void CheckClickFocus(float dpi, bool clickInside, bool mouseOnlyTarget = false)
{
    FocusTestWindow window;
    window.SetDpiOverride(dpi);
    window.SetStealFocusOnClick(false);
    auto field = std::make_shared<FocusProbe>();
    auto root = std::make_shared<OverlayPanel>();
    root->AddChildAt(field, 0.0f, 0.0f);
    auto menu = std::make_shared<MouseOnlyProbe>();
    if (mouseOnlyTarget)
        root->AddChildAt(menu, 100.0f, 0.0f);
    auto scene = std::make_unique<Scene>();
    scene->SetRoot(root);
    window.SetScene(std::move(scene));
    // Keep a non-focusable background around the field, as on a settings page.
    root->ArrangeInLayout({0.0f, 0.0f, 200.0f, 100.0f});
    field->ArrangeInLayout({0.0f, 0.0f, 80.0f, 30.0f});
    if (mouseOnlyTarget)
        menu->ArrangeInLayout({100.0f, 0.0f, 80.0f, 30.0f});
    window.FocusVisual(field.get());

    const int x = static_cast<int>((clickInside ? 20.0f : 150.0f) * dpi / 96.0f);
    const int y = static_cast<int>(15.0f * dpi / 96.0f);
    window.DispatchImportedMessage(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    window.DispatchImportedMessage(WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    window.DispatchImportedMessage(WM_CHAR, L'a', 0);
    const bool keepsFocus = clickInside || mouseOnlyTarget;
    REQUIRE(field->blurCount == (keepsFocus ? 0 : 1));
    REQUIRE(field->charCount == (keepsFocus ? 1 : 0));

    // Repeated clicks on the background must not submit the field again.
    window.DispatchImportedMessage(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    window.DispatchImportedMessage(WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    REQUIRE(field->blurCount == (keepsFocus ? 0 : 1));
}
} // namespace

TEST_CASE(thread_timer_can_be_cancelled_without_a_host_window)
{
    const auto first = SetTimer(nullptr, 0, 20, nullptr);
    const auto second = SetTimer(nullptr, 0, 20, nullptr);
    REQUIRE(first != 0 && second != 0 && first != second);
    REQUIRE(KillTimer(nullptr, first));
    REQUIRE(!KillTimer(nullptr, first));
    REQUIRE(KillTimer(nullptr, second));
}

TEST_CASE(window_background_click_blurs_field_and_stops_text_input)
{
    for (float dpi : {96.0f, 120.0f, 144.0f, 192.0f})
        CheckClickFocus(dpi, false);
}

TEST_CASE(window_click_inside_focused_field_keeps_text_input)
{
    for (float dpi : {96.0f, 120.0f, 144.0f, 192.0f})
        CheckClickFocus(dpi, true);
}

TEST_CASE(window_mouse_only_click_target_keeps_text_field_focus)
{
    for (float dpi : {96.0f, 120.0f, 144.0f, 192.0f})
        CheckClickFocus(dpi, false, true);
}

TEST_CASE(scene_clears_dirty_visual_pointer_when_child_is_destroyed)
{
    FocusTestWindow window;
    auto root = std::make_shared<RemovingPanel>();
    auto child = std::make_shared<FocusProbe>();
    root->AddChild(child);
    auto scene = std::make_unique<Scene>();
    scene->SetRoot(root);
    window.SetScene(std::move(scene));
    // Mark the child as the dirty-path source, then destroy it while the scene stays alive.
    window.InvalidateMeasure(child.get());
    const Visual *raw = child.get();
    child.reset();
    root->DropChild(const_cast<Visual *>(raw));
    // Relayout must not dereference the freed visual as the cached dirty-path source.
    window.Relayout();
    REQUIRE(true);
}
