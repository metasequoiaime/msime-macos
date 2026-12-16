// =====================================================================================================
// 临时实现（TEMPORARY）——settings 负责人移植 server/src/settings/native/native_settings_update_download.cpp
// （它还依赖 bcrypt.h / WinHTTP）之后删除本文件与 app.cmake 里引用它的那一行。
// =====================================================================================================
// server-core 的 update_check 引用这几个函数；输入法进程在这之前不自动下载安装包：Download 一律失败，
// 校验函数照参考实现的规则实现。
#include "settings/native/native_settings_update_download.h"

#include <cctype>


namespace native_settings::update_download
{
Result Download(const Request &request)
{
    Result result;
    result.outcome = Outcome::Failed;
    result.message = "macOS 版暂不支持在输入法进程内下载安装包";
    (void)request;
    return result;
}

bool IsSha256Hex(const std::string &text)
{
    if (text.size() != 64)
        return false;
    for (const char ch : text)
    {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
            return false;
    }
    return true;
}

bool IsInstallerName(const std::string &name)
{
    // 参考实现：MetasequoiaIME_Setup_v<版本>.exe；macOS（server-core 约定）：MetasequoiaIME_macOS_v<版本>.pkg。
    std::string lower;
    for (const char ch : name)
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    const std::string prefix = "metasequoiaime_macos_v";
    const std::string suffix = ".pkg";
    if (lower.size() <= prefix.size() + suffix.size() || lower.compare(0, prefix.size(), prefix) != 0 ||
        lower.compare(lower.size() - suffix.size(), suffix.size(), suffix) != 0)
        return false;
    for (size_t i = prefix.size(); i < lower.size() - suffix.size(); ++i)
    {
        const char ch = lower[i];
        if (!std::isdigit(static_cast<unsigned char>(ch)) && ch != '.')
            return false;
    }
    return true;
}

bool FileMatchesDigest(const std::filesystem::path &path, const std::string &expected_hex)
{
    (void)path;
    (void)expected_hex;
    // 临时实现不下载，也就没有要核对的安装包。
    return false;
}
} // namespace native_settings::update_download
