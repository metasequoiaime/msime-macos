#pragma once

#include <string>
#include <vector>

// 文本输入源（Text Input Sources，HIToolbox 的 TIS* API）。对应参考实现里 input.dll 的
// InstallLayoutOrTip / SetDefaultLayoutOrTip 与 HKCU\Control Panel\International\User Profile。
// HIToolbox 不保证线程安全：只在主线程调用。实现在 input_source.mm。
namespace msime::mac::input_source
{
// 输入法 bundle id，也是各输入模式 id 的前缀（.Chinese 等）。
inline constexpr char kBundleId[] = "com.metasequoiaime.inputmethod.MetasequoiaIME";

struct SourceInfo
{
    std::string id;           // kTISPropertyInputSourceID
    std::string bundle_id;    // kTISPropertyBundleID
    std::string localized_name;
    bool enabled = false;
    bool selected = false;
    bool select_capable = false;
    bool enable_capable = false;
    std::string language;
    bool is_input_mode = false; // kTISTypeKeyboardInputMode（而不是 bundle 本身那一项）
};

// 属于 bundle_id 的全部输入源（含未启用的）。
std::vector<SourceInfo> SourcesForBundle(const std::string &bundle_id = kBundleId);

// 把 bundle 注册给系统（TISRegisterInputSource）。装到 ~/Library/Input Methods 之后、系统还没
// 发现它之前调用。bundle_path 为空时用 ~/Library/Input Methods/msime-macos.app。
bool RegisterBundle(const std::string &bundle_path = {});

// 启用 bundle 下全部可启用的输入源。全部已启用返回 true。
bool EnableAll(const std::string &bundle_id = kBundleId);

// 切换到 bundle 下的第一个可选输入模式（TISSelectInputSource）。
bool SelectPrimary(const std::string &bundle_id = kBundleId);

// 当前键盘输入源是否属于 bundle_id。
bool IsCurrentSourceFromBundle(const std::string &bundle_id = kBundleId);

// 打开「系统设置 → 键盘 → 输入法」。
void OpenKeyboardSettings();

// 默认安装位置 ~/Library/Input Methods/msime-macos.app。
std::string DefaultInstalledBundlePath();
} // namespace msime::mac::input_source
