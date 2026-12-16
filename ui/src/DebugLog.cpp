#include "DebugLog.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <sys/time.h>

#include "mac/HostInternal.h"

namespace msimeui
{
namespace
{
std::string GetLogPath()
{
    // 参考实现写在 exe 旁边；macOS 上 .app 里不可写，放到 ~/Library/Logs/MetasequoiaIME/。
    const char *home = std::getenv("HOME");
    if (home && *home)
    {
        return std::string(home) + "/Library/Logs/MetasequoiaIME/msimeui-debug.log";
    }
    return mac::ExecutableDirectory() + "/msimeui-debug.log";
}
} // namespace

bool DebugLogEnabled()
{
    static const bool enabled = [] {
        const char *value = std::getenv("MSIMEUI_DEBUG_LOG");
        return value && value[0] == '1';
    }();
    return enabled;
}

void DebugLog(const std::string &message)
{
    if (!DebugLogEnabled())
    {
        return;
    }

    timeval tv = {};
    gettimeofday(&tv, nullptr);
    std::tm local = {};
    const std::time_t seconds = tv.tv_sec;
    localtime_r(&seconds, &local);

    char buffer[2048] = {};
    const int count = std::snprintf(buffer, sizeof(buffer), "[%02d:%02d:%02d.%03d] %s\n", local.tm_hour, local.tm_min,
                                    local.tm_sec, static_cast<int>(tv.tv_usec / 1000), message.c_str());
    if (count <= 0)
    {
        return;
    }

    std::fputs(buffer, stderr);
    if (FILE *file = std::fopen(GetLogPath().c_str(), "a"))
    {
        std::fputs(buffer, file);
        std::fclose(file);
    }
}
} // namespace msimeui
