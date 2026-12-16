#pragma once

#include <filesystem>

// 可执行文件、资源和用户目录的位置。对应参考实现里 GetModuleFileNameW + parent_path()、
// SHGetKnownFolderPath 等用法。实现在 app_paths.cpp，纯 C++（_NSGetExecutablePath），任何线程可调。
namespace msime::mac
{
// 当前进程可执行文件的绝对路径（已解析符号链接）。失败返回空。
std::filesystem::path ExecutablePath();
// 可执行文件所在目录。
std::filesystem::path ExecutableDirectory();
// 可执行文件位于某个 .app 的 Contents/MacOS 里时返回该 .app 的路径，否则返回空。
std::filesystem::path EnclosingAppBundle();
// 只读资源目录：在 .app 里是 Contents/Resources，否则（命令行工具、测试、开发构建）是可执行文件
// 所在目录。参考实现在「exe 旁边」找的 assets/opencc、dict 等都换成在这里找。
std::filesystem::path ResourceDirectory();
// 用户主目录（$HOME，取不到时用 getpwuid）。
std::filesystem::path HomeDirectory();
// ~/Library/Logs/MetasequoiaIME（不创建）。
std::filesystem::path UserLogsDirectory();
// 每用户的临时目录（$TMPDIR，即 /var/folders/... 下那一份）。对应 GetTempPathW。
std::filesystem::path TemporaryDirectory();
} // namespace msime::mac
