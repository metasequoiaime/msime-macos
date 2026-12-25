#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <vector>

// macOS：盯住 <DataDir>/models 子树的文件名变化（目录本身 + 一级子目录的 mtime/inode 指纹）。
// 模型落位用同目录 .part 原子改名，删除/手动放置都是目录项变化；目录不在、读不了或指纹变了
// 一律报告「可能变了」，调用方照旧去盘上重新解析。
class ModelDirectoryWatch
{
  public:
    ModelDirectoryWatch() = default;
    ~ModelDirectoryWatch() = default;
    ModelDirectoryWatch(const ModelDirectoryWatch &) = delete;
    ModelDirectoryWatch &operator=(const ModelDirectoryWatch &) = delete;

    // 自上一次调用以来 directory 子树确定没有名字变化时返回 true。换了目录、第一次调用、
    // 目录不可读或指纹变化时返回 false，并更新指纹。
    bool Unchanged(const std::filesystem::path &directory);

  private:
    struct Entry
    {
        std::string name;
        std::uint64_t dev = 0;
        std::uint64_t ino = 0;
        std::int64_t mtime_sec = 0;
        std::int64_t mtime_nsec = 0;

        bool operator==(const Entry &) const = default;
    };

    static Entry MakeEntry(const std::string &name, const struct stat &st);
    bool EntriesUnchanged() const;
    static bool Snapshot(const std::filesystem::path &directory, std::vector<Entry> &entries);

    std::filesystem::path directory_;
    std::vector<Entry> entries_;
    bool have_snapshot_ = false;
};

// ApplyConfiguration 每键都要解析三个模型路径（各一次 stat，生产环境还要读数据目录）。
// 结果只取决于数据目录、模型 id 和 models 子树里有哪些文件，所以按 ModelDirectoryWatch 缓存：
// 子树没变就复用上一次的解析，变了（或判断不了）就照原样重新解析。解析函数本身不变。
class ModelPathCache
{
  public:
    void Revalidate();

    std::string Collocation(const std::string &model_id);
    std::string NeuralDesktop();
    std::string LatticeLanguageModel();

  private:
    ModelDirectoryWatch watch_;
    std::optional<std::pair<std::string, std::string>> collocation_;
    std::optional<std::string> neural_desktop_;
    std::optional<std::string> lattice_language_model_;
};
