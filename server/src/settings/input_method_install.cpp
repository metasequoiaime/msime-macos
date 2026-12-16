#include "input_method_install.h"

#include "platform/mac/input_source.h"
#include "platform/mac/string_convert.h"

#include <cstring>
#include <string>
#include <vector>

namespace input_method_install
{
namespace
{

// Used by the installer, which starts the settings program as the original user with this switch.
constexpr char kRegisterProfileSwitch[] = "--register-profile";

// 参考实现读回键盘列表确认那一项真的在；这里读回输入源列表：bundle 下每个可启用的输入源都已启用。
bool AlreadyListed()
{
    bool any = false;
    for (const auto &source : msime::mac::input_source::SourcesForBundle())
    {
        if (!source.enable_capable)
            continue;
        any = true;
        if (!source.enabled)
            return false;
    }
    return any;
}

// CommandLineToArgvW 的简化版：空白分隔，双引号包住的部分算一个参数。
std::vector<std::string> SplitCommandLine(const std::wstring &line)
{
    std::vector<std::string> args;
    std::wstring current;
    bool quoted = false;
    bool has_token = false;
    for (const wchar_t ch : line)
    {
        if (ch == L'"')
        {
            quoted = !quoted;
            has_token = true;
            continue;
        }
        if (!quoted && (ch == L' ' || ch == L'\t'))
        {
            if (has_token)
                args.push_back(msime::text::WideToUtf8(current));
            current.clear();
            has_token = false;
            continue;
        }
        current.push_back(ch);
        has_token = true;
    }
    if (has_token)
        args.push_back(msime::text::WideToUtf8(current));
    return args;
}

} // namespace

bool EnsureInKeyboardList()
{
    if (AlreadyListed())
        return true;
    // 刚拷进 ~/Library/Input Methods 的 bundle 系统可能还没发现，先注册一次。
    if (msime::mac::input_source::SourcesForBundle().empty())
        msime::mac::input_source::RegisterBundle();
    msime::mac::input_source::EnableAll();
    // Trust the input source list, not the return value.
    return AlreadyListed();
}

int RunRegisterProfileIfRequested(const wchar_t *commandLine)
{
    // Parsed, not compared with wcscmp: anything that adds quotes or spaces would otherwise silently open the settings
    // window instead, which the installer waits on forever.
    if (commandLine == nullptr || *commandLine == L'\0')
        return -1;
    const std::vector<std::string> args = SplitCommandLine(commandLine);
    const bool requested = args.size() == 1 && args[0] == kRegisterProfileSwitch;
    if (!requested)
        return -1;
    return EnsureInKeyboardList() ? 0 : 1;
}

int RunRegisterProfileIfRequested(int argc, const char *const *argv)
{
    // argv[0] 是程序路径。Finder / LaunchServices 启动时可能带 -psn_ 参数，不算 --register-profile。
    if (argc != 2 || argv == nullptr || argv[1] == nullptr || std::strcmp(argv[1], kRegisterProfileSwitch) != 0)
        return -1;
    return EnsureInKeyboardList() ? 0 : 1;
}

} // namespace input_method_install
