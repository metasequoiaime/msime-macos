#include "common_utils.h"

#include "platform/mac/app_paths.h"
#include "platform/mac/string_convert.h"

#include <sys/stat.h>

#include <cstdlib>
#include <filesystem>
#include <string>

// macOS 版的数据目录规则。参考实现的顺序是：METASEQUOIA_IME_DATA_DIR → 安装器写在注册表
// HKLM\Software\Metasequoia\MetasequoiaIME 的 DataDir → %LOCALAPPDATA%\metasequoiaime。
// macOS 没有安装器选择数据目录这一步（也没有注册表），第二项不存在，其余与引擎的
// engine/core/data_path.h data_directory() 完全一致：
//   METASEQUOIA_IME_DATA_DIR（绝对路径）→ ~/Library/Application Support/metasequoiaime。
// Windows 上为中等完整性进程补 ACL / 完整性标签的那段（EnsureMediumIntegrityWritable*）在
// macOS 上没有对应概念，换成「目录存在、文件对属主可写」。

namespace
{
constexpr char kAppName[] = "metasequoiaime";

// 对应参考实现的 IsUsableAbsolutePath：必须是绝对路径，且不能有空路径段（"a//b"）。
bool IsUsableAbsolutePath(const std::string &path)
{
    if (path.empty() || path[0] != '/')
    {
        return false;
    }
    return path.find("//") == std::string::npos;
}

std::string QueryEnvironment(const char *name)
{
    const char *value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

// 对应 ClearReadOnlyAttribute：属主没有写权限时补上。
void EnsureOwnerWritable(const std::filesystem::path &path)
{
    struct stat info{};
    if (::stat(path.c_str(), &info) != 0)
    {
        return;
    }
    if ((info.st_mode & S_IWUSR) == 0)
    {
        ::chmod(path.c_str(), (info.st_mode & 07777) | S_IWUSR);
    }
}
} // namespace

namespace CommonUtils
{
std::wstring get_local_appdata_path_w()
{
    const std::filesystem::path home = msime::mac::HomeDirectory();
    if (home.empty() || !IsUsableAbsolutePath(home.string()))
    {
        return {};
    }
    return msime::text::Utf8ToWide((home / "Library" / "Application Support").string());
}

std::wstring get_ime_data_path_w()
{
    // Resolution order, shared with the engine (engine/core/data_path.h): explicit environment
    // override, then the default under ~/Library/Application Support. Resolved on every call, not
    // cached: tests relocate the profile between cases inside one process.
    const std::string from_env = QueryEnvironment("METASEQUOIA_IME_DATA_DIR");
    if (IsUsableAbsolutePath(from_env))
    {
        return msime::text::Utf8ToWide(from_env);
    }

    const std::wstring base = get_local_appdata_path_w();
    if (base.empty())
    {
        return {};
    }
    return (std::filesystem::path(base) / kAppName).wstring();
}

std::wstring get_ime_config_dir_w()
{
    // Configuration normally lives in the data directory. The separate override exists for tests
    // that must redirect config writes without moving the dictionaries with them: the engine
    // resolves its own data directory (engine/core/data_path.h), so METASEQUOIA_IME_DATA_DIR
    // would take the dictionaries along. Nothing in the product sets this.
    const std::string from_env = QueryEnvironment("METASEQUOIA_IME_CONFIG_DIR");
    if (IsUsableAbsolutePath(from_env))
    {
        return msime::text::Utf8ToWide(from_env);
    }
    return get_ime_data_path_w();
}

void ensure_ime_data_writable()
{
    const std::wstring dir = get_ime_config_dir_w();
    if (dir.empty())
    {
        return;
    }
    const std::filesystem::path directory(dir);
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    EnsureOwnerWritable(directory);
    static const char *const kFiles[] = {"config.toml", "config.base.toml", "config.default.toml", "config.toml.tmp"};
    for (const char *name : kFiles)
    {
        EnsureOwnerWritable(directory / name);
    }
}
} // namespace CommonUtils
