#include "settings/local_asr_download.h"

#include "platform/mac/app_paths.h"
#include "engine/core/data_path.h"
#include "platform/mac/crypto.h"
#include "platform/mac/file_dialog.h"
#include "utils/common_utils.h"
#include "utils/http_client.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <mutex>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

extern char **environ;

namespace local_asr_download
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr const char *kManifestName = "msime-model.json";
constexpr const char *kCatalogName = "local-asr-models.json";

std::mutex g_mutex;
std::string g_active_id;
std::string g_state = "absent";
int g_progress = 0;
std::string g_error;
std::map<std::string, std::string> g_errors;

std::string TrimSlash(std::string text)
{
    while (!text.empty() && text.back() == '/')
        text.pop_back();
    return text;
}

fs::path ResourcePath(const std::string &relative)
{
    std::error_code ec;
    fs::path base = msime::mac::ResourceDirectory();
    fs::path candidate = base / relative;
    if (fs::exists(candidate, ec))
        return candidate;
    // 开发构建的 settings app 位于 build/app/..；主 app 可能有独立的 Resources。
    for (const char *prefix : {"../Resources/", "../../Resources/"})
    {
        fs::path fallback = base / prefix / relative;
        if (fs::exists(fallback, ec))
            return fallback;
    }
    return candidate;
}

Json LoadCatalog()
{
    std::ifstream input(ResourcePath(kCatalogName), std::ios::binary);
    if (!input)
        return Json{{"models", Json::array()}};
    try
    {
        Json catalog = Json::parse(input);
        if (!catalog.is_object() || !catalog.contains("models") || !catalog["models"].is_array())
            return Json{{"models", Json::array()}};
        return catalog;
    }
    catch (...)
    {
        return Json{{"models", Json::array()}};
    }
}

const Json *FindModel(const Json &catalog, const std::string &id)
{
    // Do not use catalog.value("models", ...) here: value() returns a copy, so a pointer
    // to one of its elements dangles as soon as this function returns.
    const auto models = catalog.find("models");
    if (models == catalog.end() || !models->is_array())
        return nullptr;
    for (const auto &entry : *models)
    {
        if (entry.is_object() && entry.value("id", std::string()) == id)
            return &entry;
    }
    return nullptr;
}

void SetStatus(const std::string &id, const std::string &state, int progress, const std::string &error)
{
    std::lock_guard lock(g_mutex);
    const bool active = state == "downloading" || state == "extracting" || state == "importing";
    if (active)
    {
        g_active_id = id;
        g_errors.erase(id);
    }
    else
    {
        g_active_id.clear();
    }
    g_state = state;
    g_progress = progress;
    g_error = error;
    if (!active)
    {
        if (!error.empty())
            g_errors[id] = error;
        else
            g_errors.erase(id);
    }
}

bool IsBusyLocked()
{
    return !g_active_id.empty();
}

bool Busy()
{
    std::lock_guard lock(g_mutex);
    return IsBusyLocked();
}

bool FileMatches(const fs::path &path, std::uint64_t size, const std::string &sha256)
{
    std::error_code error;
    if (!fs::is_regular_file(path, error) || fs::file_size(path, error) != size || error)
        return false;
    std::ifstream input(path, std::ios::binary);
    if (!input)
        return false;
    msime::mac::crypto::Sha256Stream stream;
    std::vector<char> buffer(1 << 20);
    while (input)
    {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (input.gcount() > 0)
            stream.Update(buffer.data(), static_cast<std::size_t>(input.gcount()));
    }
    return msime::mac::crypto::ToHex(stream.Finish()) == sha256;
}

bool DownloadFile(const std::string &url, std::uint64_t expected_size, const std::string &sha256,
                  const fs::path &destination, const std::string &model_id, std::string &error)
{
    std::error_code directory_error;
    std::filesystem::create_directories(destination.parent_path(), directory_error);
    if (directory_error)
    {
        error = "无法创建模型下载目录";
        return false;
    }
    const fs::path part = destination.string() + ".part";
    std::ofstream output(part, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        error = "无法创建模型下载文件";
        return false;
    }
    msime::mac::crypto::Sha256Stream digest;
    std::uint64_t received = 0;
    HttpClient::Request request;
    request.url = url;
    request.connect_timeout_ms = 15000;
    request.receive_timeout_ms = 30000;
    request.total_timeout_ms = 0;
    request.follow_redirects = true;
    request.max_body_bytes = expected_size ? expected_size + 1 : 0;
    const HttpClient::Response response = HttpClient::PerformStreaming(request, [&](const char *data, std::size_t size, long long) {
        output.write(data, static_cast<std::streamsize>(size));
        if (!output)
            return false;
        digest.Update(data, size);
        received += size;
        if (expected_size > 0 && received > expected_size)
            return false;
        const int percent = expected_size > 0 ? static_cast<int>((received * 100) / expected_size) : 0;
        SetStatus(model_id, "downloading", std::clamp(percent, 0, 99), {});
        return true;
    });
    output.close();
    if (!response.transport_ok)
    {
        std::error_code ec;
        fs::remove(part, ec);
        error = response.error.empty() ? "模型下载失败" : ("模型下载失败：" + response.error);
        return false;
    }
    if (response.status != 200)
    {
        std::error_code ec;
        fs::remove(part, ec);
        error = "模型下载失败：HTTP " + std::to_string(response.status);
        return false;
    }
    if ((expected_size && received != expected_size) ||
        (!sha256.empty() && msime::mac::crypto::ToHex(digest.Finish()) != sha256))
    {
        std::error_code ec;
        fs::remove(part, ec);
        error = "模型下载文件校验失败";
        return false;
    }
    std::error_code ec;
    fs::rename(part, destination, ec);
    if (ec)
    {
        fs::remove(part, ec);
        error = "无法保存模型下载文件";
        return false;
    }
    return true;
}

int RunCommand(const std::vector<std::string> &args)
{
    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (const auto &arg : args)
        argv.push_back(const_cast<char *>(arg.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    // 静默 stderr，tar 的错误由退出码判断。
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    const int rc = posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0)
        return -1;
    int status = 0;
    if (waitpid(pid, &status, 0) < 0)
        return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool SafeTarArchive(const fs::path &archive)
{
    int pipefd[2]{};
    if (pipe(pipefd) != 0)
        return false;
    pid_t pid = fork();
    if (pid < 0)
    {
        close(pipefd[0]); close(pipefd[1]);
        return false;
    }
    if (pid == 0)
    {
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[0]); close(pipefd[1]);
        execl("/usr/bin/tar", "tar", "-tjf", archive.c_str(), nullptr);
        _exit(127);
    }
    close(pipefd[1]);
    FILE *stream = fdopen(pipefd[0], "r");
    if (!stream)
    {
        close(pipefd[0]);
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        return false;
    }
    char *line = nullptr;
    size_t capacity = 0;
    bool safe = true;
    while (getline(&line, &capacity, stream) >= 0)
    {
        std::string name(line);
        while (!name.empty() && (name.back() == '\n' || name.back() == '\r'))
            name.pop_back();
        if (name.empty() || name.front() == '/' || name.find("..") != std::string::npos)
        {
            safe = false;
            break;
        }
    }
    free(line);
    fclose(stream);
    int status = 0;
    waitpid(pid, &status, 0);
    return safe && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool HasRegularFile(const fs::path &path)
{
    std::error_code ec;
    if (!fs::is_directory(path, ec))
        return fs::is_regular_file(path, ec);
    for (fs::recursive_directory_iterator entry(path, ec), end; !ec && entry != end; entry.increment(ec))
    {
        if (entry->is_regular_file(ec))
            return true;
    }
    return false;
}

bool InstallFromArchive(const Json &entry, const fs::path &archive, const std::string &model_id, bool imported,
                        std::string &error)
{
    const fs::path target = ModelDirectory(model_id);
    const fs::path staging = target.parent_path() / (target.filename().string() + ".staging");
    std::error_code ec;
    fs::remove_all(staging, ec);
    fs::create_directories(staging, ec);
    if (ec)
    {
        error = "无法创建模型临时目录";
        return false;
    }
    SetStatus(model_id, "extracting", 0, {});
    if (RunCommand({"/usr/bin/tar", "-xjf", archive.string(), "-C", staging.string(), "--strip-components=1",
                    "--no-same-owner", "--no-same-permissions"}) != 0)
    {
        error = "模型压缩包解压失败";
        fs::remove_all(staging, ec);
        return false;
    }
    if (entry.contains("extra") && entry["extra"].is_array())
    {
        for (const auto &extra : entry["extra"])
        {
            if (!extra.is_object())
                continue;
            const std::string name = extra.value("name", std::string());
            if (name.empty() || name.find('/') != std::string::npos || name.find("..") != std::string::npos)
                continue;
            const fs::path destination = staging / name;
            bool copied = false;
            const std::string resource = extra.value("resource", std::string());
            if (!resource.empty())
            {
                const fs::path local = ResourcePath("voice-models/" + resource);
                if (fs::is_regular_file(local, ec))
                {
                    fs::copy_file(local, destination, fs::copy_options::overwrite_existing, ec);
                    copied = !ec;
                }
            }
            if (!copied)
            {
                const std::string url = extra.value("url", std::string());
                if (url.empty())
                {
                    error = "缺少模型附加文件 " + name;
                    fs::remove_all(staging, ec);
                    return false;
                }
                const std::uint64_t size = extra.value("size", std::uint64_t{0});
                const std::string sha = extra.value("sha256", std::string());
                if (!DownloadFile(url, size, sha, destination, model_id, error))
                {
                    fs::remove_all(staging, ec);
                    return false;
                }
                copied = true;
            }
            if (!copied || (extra.contains("size") && extra["size"].is_number_unsigned() &&
                            !FileMatches(destination, extra["size"].get<std::uint64_t>(),
                                         extra.value("sha256", std::string()))))
            {
                error = "模型附加文件校验失败：" + name;
                fs::remove_all(staging, ec);
                return false;
            }
        }
    }
    // `extra` files (for example bpe.vocab copied from Resources or downloaded separately)
    // are part of the installed file list, so validate the complete set after adding them.
    if (entry.contains("files") && entry["files"].is_object())
    {
        for (auto it = entry["files"].begin(); it != entry["files"].end(); ++it)
        {
            if (!it.value().is_string())
                continue;
            const std::string relative = it.value().get<std::string>();
            if (relative.empty())
                continue;
            if (!HasRegularFile(staging / relative))
            {
                error = "模型压缩包缺少 " + relative;
                fs::remove_all(staging, ec);
                return false;
            }
        }
    }
    if (entry.contains("license") || entry.contains("notice"))
    {
        std::ofstream notice(staging / "NOTICE.md", std::ios::binary | std::ios::trunc);
        notice << "# " << entry.value("title", model_id) << "（本地语音识别模型）\n\n"
               << "- 许可：" << (entry.contains("license") && entry["license"].is_object()
                                    ? entry["license"].value("spdx", std::string())
                                    : std::string())
               << "\n";
        if (entry.contains("license") && entry["license"].is_object() &&
            entry["license"].contains("notice"))
            notice << "- 说明：" << entry["license"]["notice"].get<std::string>() << "\n";
    }
    {
        // 清单最后写入：有清单才算安装完成（helper 也按这个判断）。
        std::ofstream manifest(staging / kManifestName, std::ios::binary | std::ios::trunc);
        manifest << entry.dump(2);
    }
    fs::remove_all(target, ec);
    fs::rename(staging, target, ec);
    if (ec)
    {
        error = "模型安装落位失败，请关闭占用该目录的程序后重试";
        fs::remove_all(staging, ec);
        return false;
    }
    return true;
}

bool InstallModel(const std::string &model_id, const fs::path &source, bool imported, std::string &error)
{
    const Json catalog = LoadCatalog();
    const Json *entry = FindModel(catalog, model_id);
    if (!entry)
    {
        error = "未知的本地模型 id";
        return false;
    }
    const Json archive = entry->value("archive", Json::object());
    const std::uint64_t size = archive.value("size", std::uint64_t{0});
    const std::string sha = archive.value("sha256", std::string());
    if (!FileMatches(source, size, sha))
    {
        error = "模型文件校验失败（需要下载清单中对应的模型压缩包）";
        return false;
    }
    if (!SafeTarArchive(source))
    {
        error = "模型压缩包路径不安全或无法读取";
        return false;
    }
    SetStatus(model_id, "importing", 0, {});
    const bool ok = InstallFromArchive(*entry, source, model_id, imported, error);
    return ok;
}
} // namespace

std::string CatalogJson()
{
    return LoadCatalog().dump();
}

fs::path ModelDirectory(const std::string &model_id)
{
    return metasequoia::data_directory() / "models" / "voice-asr" / model_id;
}

std::map<std::string, ModelStatus> GetStatuses()
{
    const Json catalog = LoadCatalog();
    std::map<std::string, ModelStatus> result;
    std::lock_guard lock(g_mutex);
    for (const auto &entry : catalog.value("models", Json::array()))
    {
        if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string())
            continue;
        const std::string id = entry["id"].get<std::string>();
        ModelStatus status;
        std::error_code ec;
        status.installed = fs::is_regular_file(ModelDirectory(id) / kManifestName, ec) && !ec;
        if (g_active_id == id)
        {
            status.state = g_state;
            status.progress = g_progress;
            status.error = g_error;
        }
        else if (status.installed)
            status.state = "ready";
        else if (auto error = g_errors.find(id); error != g_errors.end())
        {
            status.state = "error";
            status.error = error->second;
        }
        else
            status.state = "absent";
        result[id] = status;
    }
    return result;
}

bool StartDownload(const std::string &model_id)
{
    {
        std::lock_guard lock(g_mutex);
        if (IsBusyLocked())
            return false;
        const Json catalog = LoadCatalog();
        if (!FindModel(catalog, model_id))
            return false;
        g_active_id = model_id;
        g_state = "downloading";
        g_progress = 0;
        g_error.clear();
        g_errors.erase(model_id);
    }
    try
    {
        std::thread([model_id] {
            std::string error;
            bool ok = false;
            try
            {
                const Json catalog = LoadCatalog();
                const Json *entry = FindModel(catalog, model_id);
                if (!entry)
                    error = "未知的本地模型 id";
                else
                {
                    const Json archive = entry->value("archive", Json::object());
                    const std::string url = archive.value("url", std::string());
                    const std::uint64_t size = archive.value("size", std::uint64_t{0});
                    const std::string sha = archive.value("sha256", std::string());
                    const fs::path cache_dir = ModelDirectory(model_id).parent_path() / ".downloads";
                    std::error_code cache_error;
                    fs::create_directories(cache_dir, cache_error);
                    const fs::path archive_path = cache_dir / (archive.value("name", std::string("model.tar.bz2")));
                    // Reuse a verified archive left by an earlier interrupted or failed install.
                    const bool cached = (size > 0 || !sha.empty()) && FileMatches(archive_path, size, sha);
                    if (!cached && !DownloadFile(url, size, sha, archive_path, model_id, error))
                        ok = false;
                    else if (!SafeTarArchive(archive_path))
                    {
                        error = "模型压缩包路径不安全或无法读取";
                        ok = false;
                    }
                    else
                        ok = InstallFromArchive(*entry, archive_path, model_id, false, error);
                }
            }
            catch (const std::exception &exception)
            {
                error = std::string("下载失败：") + exception.what();
                ok = false;
            }
            catch (...)
            {
                error = "下载失败：未知错误";
                ok = false;
            }
            SetStatus(model_id, ok ? "absent" : "error", 0, ok ? std::string() : error);
        }).detach();
    }
    catch (...)
    {
        SetStatus(model_id, "error", 0, "无法启动模型下载线程");
        return false;
    }
    return true;
}

bool Import(const std::string &model_id, const std::filesystem::path &source)
{
    {
        std::lock_guard lock(g_mutex);
        if (IsBusyLocked())
            return false;
        g_active_id = model_id;
        g_state = "importing";
        g_progress = 0;
        g_error.clear();
        g_errors.erase(model_id);
    }
    try
    {
        std::thread([model_id, source] {
            std::string error;
            bool ok = false;
            try
            {
                ok = InstallModel(model_id, source, true, error);
            }
            catch (const std::exception &exception)
            {
                error = std::string("导入失败：") + exception.what();
                ok = false;
            }
            catch (...)
            {
                error = "导入失败：未知错误";
                ok = false;
            }
            SetStatus(model_id, ok ? "absent" : "error", 0, ok ? std::string() : error);
        }).detach();
    }
    catch (...)
    {
        SetStatus(model_id, "error", 0, "无法启动模型导入线程");
        return false;
    }
    return true;
}

bool Delete(const std::string &model_id)
{
    {
        std::lock_guard lock(g_mutex);
        if (g_active_id == model_id)
            return false;
    }
    std::error_code ec;
    fs::remove_all(ModelDirectory(model_id), ec);
    std::lock_guard lock(g_mutex);
    g_errors.erase(model_id);
    if (g_active_id == model_id)
    {
        g_active_id.clear();
        g_state = "absent";
        g_progress = 0;
        g_error.clear();
    }
    return !ec;
}

std::filesystem::path PromptForFile()
{
    return msime::mac::PromptOpenFile("选择本地语音模型压缩包", {"bz2"});
}
} // namespace local_asr_download
