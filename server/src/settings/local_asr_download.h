#pragma once

// macOS：本地语音模型目录的下载、导入与删除（对应 Windows settings/local_asr_download）。
// 模型清单来自随包 Resources/local-asr-models.json；模型落到 <DataDir>/models/voice-asr/<id>，
// 目录里的 msime-model.json 最后写入，helper 以此判断安装完成。
#include <filesystem>
#include <map>
#include <string>

namespace local_asr_download
{
struct ModelStatus
{
    std::string state; // absent | downloading | extracting | importing | ready | error
    int progress = 0;
    std::string error;
    bool installed = false;
};

std::map<std::string, ModelStatus> GetStatuses();
bool StartDownload(const std::string &model_id);
bool Import(const std::string &model_id, const std::filesystem::path &source);
bool Delete(const std::string &model_id);
std::filesystem::path PromptForFile();
std::filesystem::path ModelDirectory(const std::string &model_id);
std::string CatalogJson();
} // namespace local_asr_download
