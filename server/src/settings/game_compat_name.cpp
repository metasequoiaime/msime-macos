#include "game_compat_name.h"

// macOS：不适用。
//
// 参考实现解决的是 Windows 上 CS2 / Dota 2（Source 2 的 imemanager.dll）只认白名单里的 TSF profile
// 名、其余输入法掉回系统默认组合窗（左上角的 CiceroUIWndFrame，独占全屏下还会把游戏甩出全屏）的
// 问题：把 HKLM 下 TSF profile 的 Description 改成白名单里的名字（需要 UAC 提权）。
//
// macOS 上没有这个机制：游戏拿到的是 IMK / NSTextInputClient 的标记文本，候选窗由输入法自己画，
// 不存在按输入法名字判断的白名单，也没有 HKLM / TSF profile 可改。所以这里只保留与平台无关的名字
// 校验，状态恒为「关」，Apply 明确失败并说明原因，设置页据此隐藏或禁用这个开关。

namespace game_compat_name
{

Status QueryStatus()
{
    return Status{};
}

bool IsValidName(const std::wstring &name)
{
    if (name.empty() || name.size() > 64)
        return false;
    for (const wchar_t ch : name)
    {
        // Quotes and backslashes would break the quoting of the elevated command line.
        if (ch < 0x20 || ch == 0x7f || ch == L'"' || ch == L'\\')
            return false;
    }
    return true;
}

bool Apply(HWND /*owner*/, bool /*enabled*/, const std::wstring & /*name*/, std::string &error)
{
    error = "macOS 上的游戏不按输入法名称判断兼容性，不需要设置游戏兼容名称。";
    return false;
}

int RunElevatedApplyIfRequested(const wchar_t * /*commandLine*/)
{
    return -1;
}

} // namespace game_compat_name
