#pragma once

// 按需下载的词库包：五笔、日语、注音、英文（含中英释义）。安装包只带空的五笔表和英文表，用户在设置的
// 「词库」页下载，或导入用浏览器下好的文件（.gz，或浏览器已经解压的原文件）。
//
// 完整性靠钉死的解压后字节数与 SHA-256。日语、注音是独立文件，校验后原子落位；五笔、英文并入 msime.db、
// english.db，再回放用户词库日志，所以用户加过、删过、调过频的词都不变。
//
// 状态以词库内容为准，不另记安装标记。下载态只在本进程内存里，同一时刻至多一个任务。

#include <filesystem>
#include <string>
#include <vector>

namespace dictionary_packs
{
enum class Kind
{
    Wubi,    // 并入 msime.db 的三张五笔表
    English, // 并入 english.db
    File,    // 整个文件放进数据目录
};

struct Pack
{
    const char *id;
    Kind kind;
    const char *asset;       // release 里的文件名，不带 .gz
    const char *target;      // Kind::File 落位的文件名
    long long download_size; // .gz 的字节数
    long long size;          // 解压后的字节数
    const char *sha256;      // 解压后的 SHA-256
};

struct Status
{
    std::string id;
    std::string state;     // absent | outdated | downloading | importing | ready | error
    int progress = 0;      // downloading 时 0–100
    std::string error;     // state == error 时的说明
    bool outdated = false; // 出错时：旧版词库还在用
    std::string url;       // 浏览器下载地址
    long long download_size = 0;
};

const std::vector<Pack> &Catalog();
std::vector<Status> GetStatuses();

// 只启动后台任务。已是最新或已有任务在进行时返回 false。
bool StartDownload(const std::string &id);
bool Import(const std::string &id, const std::filesystem::path &source);
// 系统「打开文件」对话框，只在主线程调用；取消时返回空路径。
std::filesystem::path PromptForFile();

// 校验 source（.gz 或解压后的文件）并装进 data_directory。失败时已有词库不变。
bool Install(const Pack &pack, const std::filesystem::path &source, const std::filesystem::path &data_directory,
             std::string &error);
} // namespace dictionary_packs
