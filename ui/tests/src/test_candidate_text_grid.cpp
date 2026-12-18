#include "tests/includes/test_framework.h"
#include "tests/includes/mac_test_support.h"

#include "msimeui/Controls.h"
#include "msimeui/DeviceResources.h"

#include "msimeui/apple/QuartzGraphics.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using msimeui::apple::AppleRef;

// macOS：参考实现这个文件里另外两个用例校验 125% 缩放、合成图集平移下的逐像素栅格化，
// 依赖 DirectComposition 图集，这里只移植与平台无关的选中候选颜色 / 底色用例。
namespace
{
class GridHiddenWindow
{
  public:
    GridHiddenWindow()
    {
        REQUIRE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
        hwnd = test::CreateHiddenHostWindow(64, 64, L"Candidate grid test");
        REQUIRE(hwnd != nullptr);
    }

    ~GridHiddenWindow()
    {
        DestroyWindow(hwnd);
        CoUninitialize();
    }

    HWND hwnd = nullptr;
};

struct Pixels
{
    UINT width = 0;
    UINT height = 0;
    std::vector<uint8_t> bgra;
};

template <typename Draw> Pixels RenderTo(QuartzDeviceContext *dc, UINT width, UINT height, float dpi, Draw &&draw)
{
    const auto format = Quartz::PixelFormat(QUARTZ_FORMAT_B8G8R8A8_UNORM, QUARTZ_ALPHA_MODE_PREMULTIPLIED);
    AppleRef<QuartzBitmap1> target;
    AppleRef<QuartzBitmap1> readback;
    REQUIRE(SUCCEEDED(dc->CreateBitmap(Quartz::SizeU(width, height), nullptr, 0,
                                       Quartz::BitmapProperties1(QUARTZ_BITMAP_OPTIONS_TARGET, format, dpi, dpi),
                                       target.GetAddressOf())));
    REQUIRE(SUCCEEDED(dc->CreateBitmap(
        Quartz::SizeU(width, height), nullptr, 0,
        Quartz::BitmapProperties1(QUARTZ_BITMAP_OPTIONS_CPU_READ | QUARTZ_BITMAP_OPTIONS_CANNOT_DRAW, format, dpi, dpi),
        readback.GetAddressOf())));
    AppleRef<QuartzImage> previous;
    dc->GetTarget(previous.GetAddressOf());
    dc->SetTarget(target.Get());
    dc->BeginDraw();
    dc->Clear(Quartz::ColorF(0x202020));
    draw();
    REQUIRE(SUCCEEDED(dc->EndDraw()));
    dc->SetTarget(previous.Get());
    REQUIRE(SUCCEEDED(readback->CopyFromBitmap(nullptr, target.Get(), nullptr)));
    QUARTZ_MAPPED_RECT mapped{};
    REQUIRE(SUCCEEDED(readback->Map(QUARTZ_MAP_OPTIONS_READ, &mapped)));
    Pixels pixels{width, height, std::vector<uint8_t>(static_cast<size_t>(width) * height * 4)};
    for (UINT row = 0; row < height; ++row)
    {
        std::copy_n(mapped.bits + static_cast<size_t>(row) * mapped.pitch, width * 4,
                    pixels.bgra.begin() + static_cast<size_t>(row) * width * 4);
    }
    readback->Unmap();
    return pixels;
}
} // namespace

// 选中文字色与选中底色都跟着选中项走，不是固定在第一项；两者互不牵连。
// 底色关掉时皮肤的选中文字色（配着底色设计）也不套用。
TEST_CASE(selected_candidate_color_and_fill_follow_selection_independently)
{
    GridHiddenWindow window;
    msimeui::DeviceResources resources;
    REQUIRE(resources.EnsureForComposition(window.hwnd));
    msimeui::CandidateList::Appearance appearance;
    appearance.textColor = appearance.labelColor = Quartz::ColorF(0x0000FF);
    appearance.rowTextSelected = appearance.rowLabelSelected = Quartz::ColorF(0xFF00FF);
    appearance.rowFillSelected = Quartz::ColorF(0x00FF00);
    appearance.showSelectedBar = false;
    msimeui::CandidateList list(32.0f);
    list.SetItems({{L"1", L"First"}, {L"2", L"Second"}});
    struct Case
    {
        bool background;
        size_t selected;
        bool recolor;
    };
    for (const Case c : {Case{false, 0, true}, Case{true, 0, true}, Case{false, 1, true}, Case{true, 1, true},
                         Case{false, 1, false}, Case{true, 1, false}})
    {
        const bool background = c.background;
        const size_t selected = c.selected;
        appearance.firstTextColor = c.recolor ? Quartz::ColorF(0xFF0000) : Quartz::ColorF(0, 0.0f);
        appearance.firstBackground = background;
        list.SetAppearance(appearance);
        list.SetSelectedIndex(selected);
        const auto size = list.Measure({240.0f, 100.0f});
        list.Arrange({0.0f, 0.0f, size.width, size.height});
        const auto pixels = RenderTo(resources.GetDeviceContext(), 240, 100, 96.0f, [&]() { list.Render(resources); });
        for (size_t index = 0; index < 2; ++index)
        {
            const auto bounds = list.GetItemBounds(index);
            REQUIRE(bounds.x >= 0 && bounds.x + bounds.width <= pixels.width);
            REQUIRE(bounds.y >= 0 && bounds.y + bounds.height <= pixels.height);
            unsigned red = 0, green = 0, blue = 0, magenta = 0;
            for (int y = static_cast<int>(std::ceil(bounds.y)); y < bounds.y + bounds.height; ++y)
            {
                for (int x = static_cast<int>(std::ceil(bounds.x)); x < bounds.x + bounds.width; ++x)
                {
                    const auto *bgra = &pixels.bgra[(y * pixels.width + x) * 4];
                    red += bgra[2] > 160 && bgra[0] < 80 && bgra[1] < 80;
                    green += bgra[1] > 160 && bgra[0] < 80 && bgra[2] < 80;
                    blue += bgra[0] > 160 && bgra[1] < 80 && bgra[2] < 80;
                    magenta += bgra[0] > 160 && bgra[2] > 160 && bgra[1] < 80;
                }
            }
            const bool isSelected = index == selected;
            REQUIRE((red > 0) == (isSelected && c.recolor));
            REQUIRE((magenta > 0) == (isSelected && !c.recolor && background));
            REQUIRE((green > 0) == (isSelected && background));
            REQUIRE((blue > 0) == (!isSelected || (!c.recolor && !background)));
        }
    }
}
