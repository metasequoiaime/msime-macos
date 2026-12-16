#include "candidate_diag_log.h"

#include <windows.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "config/ime_config.h"
#include "diagnostic_log_naming.h"
#include "msime_version.h"
#include "platform/mac/app_paths.h"
#include "platform/mac/string_convert.h"
#include "utils/common_utils.h"

namespace
{
constexpr unsigned long long kMaxLogBytes = 4ull * 1024ull * 1024ull;

// Shared budget for both channels. The folder is a diagnostic aid, not an
// archive, and every session adds one or two files.
constexpr size_t kMaxLogFiles = 10;

// How many names to try when another process already wrote a file for the same
// second before giving up and keeping the name of the last attempt.
constexpr unsigned kMaxNameAttempts = 100;

struct ChannelState
{
    bool resolved = false;
    std::wstring path;
};

std::mutex g_log_mutex;
bool g_directory_resolved = false;
std::wstring g_log_directory;
ChannelState g_server_channel;
ChannelState g_tsf_channel;

std::wstring EnsureDirectory(const std::wstring &path)
{
    if (path.empty())
        return {};
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path), ec);
    if (!std::filesystem::is_directory(std::filesystem::path(path), ec))
        return {};
    return path;
}

std::wstring JoinPath(const std::wstring &directory, const std::wstring &name)
{
    return (std::filesystem::path(directory) / std::filesystem::path(name)).wstring();
}

bool PathExists(const std::wstring &path)
{
    struct stat info{};
    return ::lstat(msime::text::WideToUtf8(path).c_str(), &info) == 0;
}

const std::wstring &ResolveLogDirectoryUnlocked()
{
    if (g_directory_resolved)
        return g_log_directory;
    g_directory_resolved = true;

    // macOS：日志按 docs/PORTING.md 写到 ~/Library/Logs/MetasequoiaIME（「控制台」app 直接可见）。
    // 参考实现放在数据目录的 logs 下（跟随安装时选的位置）；这里把它降为后备。
    g_log_directory = EnsureDirectory(DiagnosticLogNaming::DefaultDirectory());
    if (!g_log_directory.empty())
        return g_log_directory;

    const std::wstring data_directory = CommonUtils::get_ime_data_path_w();
    if (!data_directory.empty())
    {
        // A development profile can point the data directory at a folder that
        // does not exist yet; create it before the logs subfolder.
        EnsureDirectory(data_directory);
        g_log_directory = EnsureDirectory(DiagnosticLogNaming::DirectoryFor(data_directory));
        if (!g_log_directory.empty())
            return g_log_directory;
    }

    // An offline redirected profile can leave the data directory unavailable;
    // diagnostics must still land somewhere the user can find and send.
    g_log_directory = EnsureDirectory((msime::mac::TemporaryDirectory() / "metasequoiaime-logs").wstring());
    return g_log_directory;
}

bool RotateIfOversizedUnlocked(const std::wstring &path)
{
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(std::filesystem::path(path), ec);
    if (ec)
        return false;
    if (size < kMaxLogBytes)
        return false;

    const std::wstring previous = path + L".1";
    // rename(2) 直接替换旧的 .1，等价于参考实现的 DeleteFileW + MoveFileW。
    return MoveFileExW(path.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

std::wstring Timestamp()
{
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t buffer[40]{};
    std::swprintf(buffer, std::size(buffer), L"%04u-%02u-%02u %02u:%02u:%02u.%03u", static_cast<unsigned>(now.wYear),
               static_cast<unsigned>(now.wMonth), static_cast<unsigned>(now.wDay), static_cast<unsigned>(now.wHour),
               static_cast<unsigned>(now.wMinute), static_cast<unsigned>(now.wSecond),
               static_cast<unsigned>(now.wMilliseconds));
    return buffer;
}

void AppendRecordUnlocked(const std::wstring &path, const std::wstring &line)
{
    const std::wstring record = Timestamp() + L" [p" + std::to_wstring(GetCurrentProcessId()) + L":t" +
                                std::to_wstring(GetCurrentThreadId()) + L"] " + line + L"\r\n";
    const std::string utf8 = wstring_to_string(record);

    // CreateFileW(FILE_APPEND_DATA, OPEN_ALWAYS) 的对应物：O_APPEND 保证两个进程同时写也不会互相覆盖。
    const std::string native = msime::text::WideToUtf8(path);
    const int fd = ::open(native.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    const bool created = fd >= 0;
    const int file = created ? fd : ::open(native.c_str(), O_WRONLY | O_APPEND | O_CLOEXEC);
    if (file < 0)
        return;
    if (created)
    {
        const char bom[] = "\xEF\xBB\xBF";
        (void)::write(file, bom, 3);
    }

    (void)::write(file, utf8.data(), utf8.size());
    ::close(file);
}

std::wstring SessionHeaderLine()
{
    const std::wstring server_state = GetConfiguredDiagnosticLogEnabled() ? L"on" : L"off";
    const std::wstring tsf_state = GetConfiguredTsfDiagnosticLogEnabled() ? L"on" : L"off";
    return L"[session] version=" + string_to_wstring(MSIME_PRODUCT_VERSION) + L" server_log=" + server_state +
           L" tsf_log=" + tsf_state;
}

// Deletes the oldest files once the folder holds more than the budget. Only
// names carrying our prefix are touched; dictionary-build.log and anything the
// user put there stays. Files still in use by either channel are skipped:
// removing one would silently restart that session's file.
void PruneOldLogsUnlocked(const std::wstring &directory)
{
    std::vector<std::wstring> names;
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(std::filesystem::path(directory), ec))
    {
        std::error_code type_error;
        if (entry.is_directory(type_error))
            continue;
        const std::wstring name = entry.path().filename().wstring();
        if (name.rfind(DiagnosticLogNaming::kFilePrefix, 0) != 0)
            continue;
        names.push_back(name);
    }

    // The current file is not on disk yet when a channel opens, so leaving one
    // slot for it keeps the folder at the budget after the first write.
    if (names.size() < kMaxLogFiles)
        return;
    std::sort(names.begin(), names.end());
    size_t excess = names.size() + 1 - kMaxLogFiles;
    for (const std::wstring &name : names)
    {
        if (excess == 0)
            break;
        const std::wstring path = JoinPath(directory, name);
        if (path == g_server_channel.path || path == g_tsf_channel.path)
            continue;
        if (DeleteFileW(path.c_str()))
            --excess;
    }
}

std::wstring ResolveChannelPathUnlocked(ChannelState &state, const wchar_t *channel)
{
    if (state.resolved)
        return state.path;
    state.resolved = true;

    const std::wstring &directory = ResolveLogDirectoryUnlocked();
    if (directory.empty())
        return state.path;

    SYSTEMTIME now{};
    GetLocalTime(&now);
    for (unsigned sequence = 1; sequence <= kMaxNameAttempts; ++sequence)
    {
        const std::wstring candidate = JoinPath(directory, DiagnosticLogNaming::FileNameFor(channel, now, sequence));
        if (!PathExists(candidate))
        {
            state.path = candidate;
            break;
        }
    }
    if (state.path.empty())
        return state.path;

    PruneOldLogsUnlocked(directory);
    return state.path;
}

void WriteToChannelUnlocked(ChannelState &state, const wchar_t *channel, const std::wstring &line)
{
    const bool opening = !state.resolved;
    const std::wstring path = ResolveChannelPathUnlocked(state, channel);
    if (path.empty())
        return;
    // A rotated file starts empty, so it needs the session header again.
    const bool rotated = RotateIfOversizedUnlocked(path);
    if (opening || rotated)
        AppendRecordUnlocked(path, SessionHeaderLine());
    AppendRecordUnlocked(path, line);
}
} // namespace

namespace DiagnosticLog
{
bool IsEnabled()
{
    return GetConfiguredDiagnosticLogEnabled();
}

void Write(const std::wstring &line)
{
    try
    {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        WriteToChannelUnlocked(g_server_channel, DiagnosticLogNaming::kServerChannel, line);
    }
    catch (...)
    {
        // Diagnostics must never affect the input path.
    }
}

void WriteTsf(const std::wstring &line)
{
    try
    {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        WriteToChannelUnlocked(g_tsf_channel, DiagnosticLogNaming::kTsfChannel, line);
    }
    catch (...)
    {
        // Diagnostics must never affect the input path.
    }
}
} // namespace DiagnosticLog
