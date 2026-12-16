// macOS 移植版：参考实现 server/tests/src/test_dictionary_replay_non_ascii_path.cpp，只改了起进程的方式。
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"

#include "engine/core/data_path.h"
#include "engine/user_dictionary/user_dictionary_journal.h"

#include <windows.h>

#include <spawn.h>
#include <sys/wait.h>

extern char **environ;

#include <filesystem>
#include <string>
#include <system_error>

namespace
{
// Runs the shipped replay tool against a data directory and reports its exit code. The installer
// launches it exactly like this and aborts the upgrade on any non-zero result.
// macOS：CreateProcessW + WaitForSingleObject + GetExitCodeProcess 换成 posix_spawn + waitpid。
// 被信号杀死（相当于 Windows 的 fastfail）时返回 128 + 信号号，仍是非零。
DWORD RunReplay(const std::filesystem::path &data_dir)
{
    // CMake writes the path as UTF-8, so decode it as such rather than through the ANSI code page.
    const std::filesystem::path exe = metasequoia::path_from_utf8(MSIME_DICTIONARY_REPLAY_EXE);
    std::string exe_arg = metasequoia::path_to_utf8(exe);
    std::string flag = "--data-dir";
    std::string dir_arg = metasequoia::path_to_utf8(data_dir);
    char *argv[] = {exe_arg.data(), flag.data(), dir_arg.data(), nullptr};
    pid_t pid = 0;
    const int spawned = posix_spawn(&pid, exe_arg.c_str(), nullptr, nullptr, argv, environ);
    REQUIRE(spawned == 0);

    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    if (WIFEXITED(status))
        return static_cast<DWORD>(WEXITSTATUS(status));
    return 128u + static_cast<DWORD>(WTERMSIG(status));
}

// Creates a data directory holding a valid journal, so the tool gets past the existence check and
// actually opens the databases through the paths it built.
std::filesystem::path SeedDataDir(const std::filesystem::path &root)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(root, ec);
    REQUIRE(!ec);
    REQUIRE(user_dictionary::ensure_user_database(metasequoia::path_to_utf8(root / L"msime_user.db")));
    REQUIRE(fs::exists(root / L"msime_user.db"));
    return root;
}
} // namespace

// A non-ASCII (e.g. Chinese) user profile path must not change how the replay tool behaves. It used to
// hand the journal API paths converted with path::string(), which goes through the ANSI code page: the
// API expects UTF-8, so a Chinese path arrived as invalid UTF-8 and the conversion threw, fastfailing
// the process with 0xC0000409. The installer treats any non-zero exit as fatal, so upgrading was
// impossible for those users. The exit code must depend on the data, never on the path encoding.
TEST_CASE(dictionary_replay_behaves_identically_under_non_ascii_data_path)
{
    namespace fs = std::filesystem;
    const fs::path unique_root = test::TempRoot() / (L"msime-replay-test-" + std::to_wstring(GetCurrentProcessId()));

    std::error_code ec;
    fs::remove_all(unique_root, ec);

    const DWORD ascii_exit = RunReplay(SeedDataDir(unique_root / L"ascii" / L"metasequoiaime"));
    const DWORD non_ascii_exit = RunReplay(SeedDataDir(unique_root / L"用户目录" / L"metasequoiaime"));

    // 0xC0000409 (STATUS_STACK_BUFFER_OVERRUN) is what MSVC's __fastfail reports for an escaping
    // exception, which is the exact regression being guarded against.
    REQUIRE(non_ascii_exit != 0xC0000409u);
    REQUIRE_EQ(non_ascii_exit, ascii_exit);

    fs::remove_all(unique_root, ec);
}
