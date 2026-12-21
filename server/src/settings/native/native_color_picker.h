#pragma once

// 外观页的候选文字取色控件：36×28 色块 + 小号描边复位按钮；点击色块打开 msimeui 自绘的
// 224×190 紧凑取色器（饱和度/亮度平面、色相条、透明度条、HEX/RGBA 格式与颜色值输入），
// 与 msime-design 的 .color-swatch / .color-picker 像素对齐，不再使用系统 NSColorPanel。

#include "settings/native/native_settings_controls.h"

#include <functional>
#include <memory>
#include <string>

namespace native_settings
{
struct ColorPickerState
{
    float h = 0.0f;
    float s = 0.0f;
    float v = 0.0f;
    float alpha = 1.0f;
    std::string format = "hex";
    std::wstring draft;
    std::string lastCss;
};

class ColorSwatch;
class ColorPickerPopup;

// Row(gap: 10px, align center) with the swatch and the reset button, like the design's
// `<View direction="row" align="center" gap={2.5}>`.
class ColorPickerControl : public Row
{
  public:
    explicit ColorPickerControl(std::wstring resetText);
    ~ColorPickerControl() override;

    void SetOnChange(std::function<void(const std::string &css)> handler);
    void SetOnReset(std::function<void()> handler);
    // Effective color shown in the swatch (alpha included) and whether the reset button is in
    // its automatic/follow-theme state.
    void SetColor(const QUARTZ_COLOR_F &color, bool automatic);

  private:
    void TogglePicker();
    void OpenPicker();
    void ClosePicker();
    void OnPopupColor(const QUARTZ_COLOR_F &color, const std::string &css);

    std::shared_ptr<ColorPickerState> state_;
    std::shared_ptr<ColorSwatch> swatch_;
    std::shared_ptr<Button> reset_;
    std::shared_ptr<ColorPickerPopup> popup_;
    std::function<void(const std::string &css)> onChange_;
    std::function<void()> onReset_;
};
} // namespace native_settings
