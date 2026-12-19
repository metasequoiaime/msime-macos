#include "model_path_cache.h"
#include "engine_input_session.h"
#include "engine/core/data_path.h"
#include "settings/lattice_model.h"
#include "settings/model_download.h"

#include <algorithm>
#include <cstdint>
#include <dirent.h>
#include <sys/stat.h>

bool ModelDirectoryWatch::Snapshot(const std::filesystem::path &directory, std::vector<Entry> &entries)
{
    entries.clear();
    struct stat root{};
    if (::stat(directory.c_str(), &root) != 0 || !S_ISDIR(root.st_mode))
        return false;
    DIR *dir = ::opendir(directory.c_str());
    if (!dir)
        return false;
    auto add = [&entries](const std::string &name, const struct stat &st) {
        Entry entry;
        entry.name = name;
        entry.dev = static_cast<std::uint64_t>(st.st_dev);
        entry.ino = static_cast<std::uint64_t>(st.st_ino);
#if defined(__APPLE__)
        entry.mtime_sec = st.st_mtimespec.tv_sec;
        entry.mtime_nsec = st.st_mtimespec.tv_nsec;
#else
        entry.mtime_sec = st.st_mtim.tv_sec;
        entry.mtime_nsec = st.st_mtim.tv_nsec;
#endif
        entries.push_back(std::move(entry));
    };
    add(".", root);
    while (dirent *item = ::readdir(dir))
    {
        const std::string name = item->d_name;
        if (name == "." || name == "..")
            continue;
        const auto child = directory / name;
        struct stat st{};
        if (::stat(child.c_str(), &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode))
            add(name, st);
    }
    ::closedir(dir);
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });
    return true;
}

bool ModelDirectoryWatch::Unchanged(const std::filesystem::path &directory)
{
    std::vector<Entry> current;
    const bool readable = Snapshot(directory, current);
    if (readable && have_snapshot_ && directory == directory_ && current == entries_)
        return true;
    directory_ = directory;
    entries_ = readable ? std::move(current) : std::vector<Entry>{};
    have_snapshot_ = readable;
    return false;
}

void ModelPathCache::Revalidate()
{
    if (watch_.Unchanged(metasequoia::data_directory() / "models"))
        return;
    collocation_.reset();
    neural_desktop_.reset();
    lattice_language_model_.reset();
}

std::string ModelPathCache::Collocation(const std::string &model_id)
{
    if (!collocation_ || collocation_->first != model_id)
        collocation_.emplace(model_id, ResolveCollocationModelPath(model_id));
    return collocation_->second;
}

std::string ModelPathCache::NeuralDesktop()
{
    if (!neural_desktop_)
        neural_desktop_ = ResolveNeuralDesktopModelPath();
    return *neural_desktop_;
}

std::string ModelPathCache::LatticeLanguageModel()
{
    if (lattice_language_model_)
        return *lattice_language_model_;
    std::string path = ResolveLatticeLanguageModelPath();
    // 有删除标记时解析每次都会再试着删掉模型（文件可能还被映射着，删不掉）。这种状态不缓存，
    // 保留逐键重试清理的原行为；结果本身在标记存在期间总是空串。
    std::error_code error;
    if (!std::filesystem::exists(lattice_model::ModelFile().parent_path() / model_download::kPendingDeleteMarker,
                                 error))
    {
        lattice_language_model_ = path;
    }
    return path;
}
