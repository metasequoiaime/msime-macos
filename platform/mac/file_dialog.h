#pragma once

#include <filesystem>
#include <string>
#include <vector>

// 系统「打开文件」对话框（NSOpenPanel 模态运行）。对应参考实现的 IFileOpenDialog。
// 只在主线程调用；取消时返回空路径。extensions 不带点，例如 {"bin"}；为空表示不限类型。
namespace msime::mac
{
std::filesystem::path PromptOpenFile(const std::string &title, const std::vector<std::string> &extensions);
} // namespace msime::mac
