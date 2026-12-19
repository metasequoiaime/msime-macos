#include "model_download.h"

#include "platform/mac/crypto.h"
#include "platform/mac/file_dialog.h"
#include "platform/mac/string_convert.h"
#include "utils/http_client.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>


namespace model_download
{

namespace
{

// macOS：BCrypt 的 SHA-256 换成 CommonCrypto（platform/mac/crypto.h），分块读法不变。
std::string Sha256Hex(const std::filesystem::path &file)
{
    std::ifstream input(file, std::ios::binary);
    if (!input)
        return {};
    msime::mac::crypto::Sha256Stream hash;
    std::vector<char> buffer(1 << 20);
    while (input)
    {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize read = input.gcount();
        if (read > 0)
            hash.Update(buffer.data(), static_cast<size_t>(read));
    }
    if (!input.eof())
        return {};
    return msime::mac::crypto::ToHex(hash.Finish());
}

std::string Utf8FromWide(const wchar_t *wide)
{
    return msime::text::WideToUtf8(wide);
}

bool IsBusy(bool downloading, bool importing)
{
    return downloading || importing;
}

} // namespace

std::filesystem::path ModelDownloader::Directory() const
{
    return ModelFile().parent_path();
}

std::filesystem::path ModelDownloader::PartFile() const
{
    // 同一卷上的临时名，校验通过后原子 rename 到位。
    return Directory() / (std::string(spec_.file) + ".part");
}

void ModelDownloader::SetState(State state, int progress, std::string error)
{
    std::lock_guard lock(mutex_);
    state_ = state;
    progress_ = progress;
    error_ = std::move(error);
}

void ModelDownloader::Fail(std::string error)
{
    SetState(State::Error, 0, std::move(error));
    std::error_code cleanup;
    std::filesystem::remove(PartFile(), cleanup);
}

// PartFile 写好之后的公共尾段：校验 -> 原子落位 -> NOTICE。下载与导入都走这里，
// 所以「文件存在 = 曾通过校验」对两条来源同样成立。
void ModelDownloader::InstallPart(bool imported)
{
    std::string verify_error;
    if (!Verify(PartFile(), verify_error))
    {
        Fail(verify_error);
        return;
    }
    std::error_code rename_error;
    std::filesystem::rename(PartFile(), ModelFile(), rename_error);
    if (rename_error)
    {
        Fail("模型落位失败");
        return;
    }
    if (spec_.superseded_file != nullptr)
    {
        std::error_code remove_error;
        std::filesystem::remove(Directory() / spec_.superseded_file, remove_error);
    }
    std::ofstream notice(Directory() / "NOTICE.md", std::ios::binary | std::ios::trunc);
    if (notice)
    {
        notice << "# " << spec_.title << "\n\n"
               << "- 来源：" << SourceUrl() << (imported ? "（用户自行下载后本地导入）" : "") << "\n"
               << "- 许可：" << spec_.license << "\n"
               << "- 文件：" << spec_.file << "（" << spec_.size << " 字节，SHA256 " << spec_.sha256 << "）\n";
        if (spec_.notice[0] != '\0')
            notice << "\n" << spec_.notice << "\n";
    }
    SetState(State::Idle, 100, {});
}

void ModelDownloader::DownloadThread()
{
    std::error_code fs_error;
    std::filesystem::create_directories(Directory(), fs_error);
    if (fs_error)
    {
        SetState(State::Error, 0, "无法创建模型目录");
        return;
    }

    // macOS：WinHTTP（30s 连接 / 发送 / 接收超时、总时长不限、跟随 302 到 CDN）换成 libcurl
    // （utils/http_client.h，代理同 NetworkProxy）。
    std::ofstream out(PartFile(), std::ios::binary | std::ios::trunc);
    bool ok = static_cast<bool>(out);
    long long received = 0;
    long status = 0;
    if (ok)
    {
        HttpClient::Request request;
        request.url = "https://" + Utf8FromWide(spec_.host) + Utf8FromWide(spec_.path);
        request.connect_timeout_ms = 30000;
        request.receive_timeout_ms = 30000;
        request.total_timeout_ms = 0;
        request.follow_redirects = true;
        bool write_failed = false;
        const HttpClient::Response response =
            HttpClient::PerformStreaming(request, [&](const char *data, std::size_t size, long long) {
                out.write(data, static_cast<std::streamsize>(size));
                if (!out)
                {
                    write_failed = true;
                    return false;
                }
                received += static_cast<long long>(size);
                if (received > spec_.size)
                    return false;
                // 总长是钉死的，进度不必依赖响应是否声明 Content-Length。
                SetState(State::Downloading, static_cast<int>((std::min)(100LL, received * 100LL / spec_.size)),
                         {});
                return true;
            });
        status = response.status;
        ok = response.transport_ok && status == 200 && !write_failed && received <= spec_.size;
    }
    out.close();

    if (!ok)
    {
        Fail(status != 0 && status != 200 ? "下载响应异常" : "下载中断");
        return;
    }
    InstallPart(false);
}

// 先复制再校验，而不是直接校验原文件：落位的 rename 必须在同一卷上原子完成，原文件
// 可能在别的盘，也不该被挪走。
void ModelDownloader::ImportThread(std::filesystem::path source)
{
    std::error_code fs_error;
    std::filesystem::create_directories(Directory(), fs_error);
    if (fs_error)
    {
        SetState(State::Error, 0, "无法创建模型目录");
        return;
    }
    std::filesystem::copy_file(source, PartFile(), std::filesystem::copy_options::overwrite_existing, fs_error);
    if (fs_error)
    {
        Fail("无法读取所选文件");
        return;
    }
    InstallPart(true);
}

// 下载与导入的公共前置。占位成功返回 true；已就绪或同类任务已在进行时 satisfied 置 true。
bool ModelDownloader::ClaimSlot(State state, bool &satisfied)
{
    satisfied = false;
    std::error_code fs_error;
    // 删除待重启时文件仍被 Server 映射着，新文件落不了位，重启前不接新的下载或导入。
    if (std::filesystem::exists(Directory() / kPendingDeleteMarker, fs_error))
        return false;
    // 落位只在校验之后发生，文件存在即曾通过校验，重下只会白白覆盖一份好文件。
    if (std::filesystem::exists(ModelFile(), fs_error) && !fs_error)
    {
        satisfied = true;
        return false;
    }
    std::lock_guard lock(mutex_);
    if (IsBusy(state_ == State::Downloading, state_ == State::Importing))
    {
        satisfied = state_ == state;
        return false;
    }
    state_ = state;
    progress_ = 0;
    error_.clear();
    return true;
}

std::string ModelDownloader::SourceUrl() const
{
    return "https://" + Utf8FromWide(spec_.host) + Utf8FromWide(spec_.path);
}

bool ModelDownloader::Verify(const std::filesystem::path &file, std::string &error) const
{
    std::error_code fs_error;
    const auto size = std::filesystem::file_size(file, fs_error);
    if (fs_error || static_cast<long long>(size) != spec_.size)
    {
        error = std::string("文件大小与 ") + spec_.source + " 不符";
        return false;
    }
    if (Sha256Hex(file) != spec_.sha256)
    {
        error = std::string("文件校验和与 ") + spec_.source + " 不符";
        return false;
    }
    return true;
}

ModelStatus ModelDownloader::GetStatus()
{
    {
        // runtime 的下载与错误态优先于磁盘：刚失败的一次比旧文件还在更值得看见。
        std::lock_guard lock(mutex_);
        if (state_ == State::Downloading)
            return {"downloading", progress_, {}};
        if (state_ == State::Importing)
            return {"importing", 0, {}};
        if (state_ == State::Error)
            return {"error", 0, error_};
    }
    std::error_code fs_error;
    if (std::filesystem::exists(Directory() / kPendingDeleteMarker, fs_error))
        return {"absent", 0, {}, true};
    if (std::filesystem::exists(ModelFile(), fs_error) && !fs_error)
        return {"ready", 100, {}};
    return {"absent", 0, {}};
}

bool ModelDownloader::StartDownload()
{
    bool satisfied = false;
    if (!ClaimSlot(State::Downloading, satisfied))
        return satisfied;
    std::thread(&ModelDownloader::DownloadThread, this).detach();
    return true;
}

bool ModelDownloader::Import(const std::filesystem::path &source)
{
    std::error_code fs_error;
    if (!std::filesystem::is_regular_file(source, fs_error) || fs_error)
        return false;
    bool satisfied = false;
    if (!ClaimSlot(State::Importing, satisfied))
        return satisfied;
    std::thread(&ModelDownloader::ImportThread, this, source).detach();
    return true;
}

std::filesystem::path ModelDownloader::PromptForFile(HWND /*owner*/) const
{
    // macOS：IFileOpenDialog 换成 NSOpenPanel（platform/mac/file_dialog.h）。spec_.pattern 形如
    // "*.lm"，取出扩展名作为文件类型过滤；参考实现另有一项「所有文件」，NSOpenPanel 不设过滤即可，
    // 这里按 spec 的类型过滤（用户仍可在面板里切到别的文件夹）。
    std::vector<std::string> extensions;
    const std::string pattern = Utf8FromWide(spec_.pattern);
    const size_t dot = pattern.rfind('.');
    if (dot != std::string::npos && dot + 1 < pattern.size() && pattern.find('*', dot) == std::string::npos)
        extensions.push_back(pattern.substr(dot + 1));
    return msime::mac::PromptOpenFile(Utf8FromWide(spec_.prompt), extensions);
}

bool ModelDownloader::Delete()
{
    {
        std::lock_guard lock(mutex_);
        if (IsBusy(state_ == State::Downloading, state_ == State::Importing))
            return false;
        // 删除也清掉上一次的错误态，页面回到「未下载」。
        state_ = State::Idle;
        progress_ = 0;
        error_.clear();
    }
    std::error_code error;
    std::filesystem::remove_all(Directory(), error);
    if (!std::filesystem::exists(ModelFile(), error))
        return true;
    if (!spec_.deferred_delete)
        return false;
    // 文件被 Server 映射着：留标记，Server 立即停用它，下次启动时删掉。
    std::ofstream marker(Directory() / kPendingDeleteMarker, std::ios::binary | std::ios::trunc);
    return static_cast<bool>(marker);
}

} // namespace model_download
