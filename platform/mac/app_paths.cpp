#include "app_paths.h"

#include <mach-o/dyld.h>
#include <pwd.h>
#include <unistd.h>

#include <climits>
#include <cstdlib>
#include <string>
#include <system_error>
#include <vector>

namespace msime::mac
{
std::filesystem::path ExecutablePath()
{
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size + 1, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0)
        return {};
    char resolved[PATH_MAX] = {};
    if (realpath(buffer.data(), resolved) != nullptr)
        return std::filesystem::path(resolved);
    return std::filesystem::path(buffer.data());
}

std::filesystem::path ExecutableDirectory()
{
    const std::filesystem::path executable = ExecutablePath();
    return executable.empty() ? std::filesystem::path() : executable.parent_path();
}

std::filesystem::path EnclosingAppBundle()
{
    const std::filesystem::path directory = ExecutableDirectory();
    if (directory.filename() != "MacOS")
        return {};
    const std::filesystem::path contents = directory.parent_path();
    if (contents.filename() != "Contents")
        return {};
    const std::filesystem::path bundle = contents.parent_path();
    if (bundle.extension() != ".app")
        return {};
    return bundle;
}

std::filesystem::path ResourceDirectory()
{
    const std::filesystem::path bundle = EnclosingAppBundle();
    if (!bundle.empty())
        return bundle / "Contents" / "Resources";
    return ExecutableDirectory();
}

std::filesystem::path HomeDirectory()
{
    if (const char *home = std::getenv("HOME"); home != nullptr && home[0] == '/')
        return std::filesystem::path(home);
    if (const passwd *entry = getpwuid(getuid()); entry != nullptr && entry->pw_dir != nullptr)
        return std::filesystem::path(entry->pw_dir);
    return {};
}

std::filesystem::path UserLogsDirectory()
{
    // 测试与 verify-macos.sh 指到别处，免得和正在运行的输入法同时写、同时轮转同一个日志文件。
    if (const char *configured = std::getenv("METASEQUOIA_IME_LOG_DIR"); configured != nullptr && configured[0] == '/')
        return std::filesystem::path(configured);
    const std::filesystem::path home = HomeDirectory();
    return home.empty() ? std::filesystem::path() : home / "Library" / "Logs" / "MetasequoiaIME";
}

std::filesystem::path TemporaryDirectory()
{
    std::error_code ec;
    std::filesystem::path path = std::filesystem::temp_directory_path(ec);
    if (ec || path.empty())
        return std::filesystem::path("/tmp");
    return path;
}
} // namespace msime::mac
