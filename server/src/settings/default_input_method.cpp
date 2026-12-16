#include "default_input_method.h"

#include "platform/mac/input_source.h"

#include <vector>

namespace default_input_method
{
namespace
{
namespace tis = msime::mac::input_source;

bool IsRegistered()
{
    return !tis::SourcesForBundle().empty();
}
} // namespace

Status QueryStatus()
{
    Status status;
    for (const auto &source : tis::SourcesForBundle())
    {
        if (source.enabled && (source.is_input_mode || source.select_capable))
            status.enabled = true;
    }
    status.is_default = status.enabled && tis::IsCurrentSourceFromBundle();
    return status;
}

bool SetAsDefault(std::string &error)
{
    const Status before = QueryStatus();
    if (before.is_default)
        return true;
    if (!IsRegistered())
        tis::RegisterBundle();
    if (!IsRegistered())
    {
        error = "水杉输入法没有在系统中注册，请重新安装输入法。";
        return false;
    }
    if (!before.enabled && !tis::EnableAll() && !QueryStatus().enabled)
    {
        error = "无法启用水杉输入法，请在「系统设置 → 键盘 → 输入法」中手动添加。";
        return false;
    }
    if (!tis::SelectPrimary())
    {
        error = "系统拒绝了切换输入法的请求，请在菜单栏的输入法菜单中手动选择水杉输入法。";
        return false;
    }
    if (!QueryStatus().is_default)
    {
        error = "系统没有应用这项设置，请在菜单栏的输入法菜单中手动选择水杉输入法。";
        return false;
    }
    return true;
}

void OpenSystemSettings(HWND /*owner*/)
{
    tis::OpenKeyboardSettings();
}

} // namespace default_input_method
