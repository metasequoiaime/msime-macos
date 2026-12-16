// macOS 移植版：参考实现 server/tests/src/test_lattice_model.cpp。「文件被占用时延迟删除」那一条按 macOS 的文件语义改写，其余原样。
// 词格语言模型 sc.lm 的按需下载：路径解析只认已落位的文件、校验拒绝字节不符的文件、删除后回到
// 未下载；Server 映射着文件时删除改留标记，Server 立即停用、文件释放后再删。消息 schema 由
// webview_contract 的 fixtures 覆盖。
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"
#include "src/session/engine_input_session.h"
#include "src/settings/lattice_model.h"

#include <Windows.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace
{
// data_directory() 经 _wdupenv_s 读 CRT 环境副本，必须用 _wputenv_s 写，同 test_neural_model。
class ScopedDataDirectory
{
  public:
    ScopedDataDirectory()
        : root_(test::TempRoot() / (L"msime-lattice-model-测试-" + std::to_wstring(GetCurrentProcessId())))
    {
        wchar_t *previous = nullptr;
        size_t size = 0;
        if (_wdupenv_s(&previous, &size, L"METASEQUOIA_IME_DATA_DIR") == 0 && previous != nullptr)
        {
            had_previous_ = true;
            previous_ = previous;
            free(previous);
        }
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
        std::filesystem::create_directories(root_, ec);
        REQUIRE(!ec);
        _wputenv_s(L"METASEQUOIA_IME_DATA_DIR", root_.wstring().c_str());
    }
    ~ScopedDataDirectory()
    {
        _wputenv_s(L"METASEQUOIA_IME_DATA_DIR", had_previous_ ? previous_.c_str() : L"");
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }
    ScopedDataDirectory(const ScopedDataDirectory &) = delete;
    ScopedDataDirectory &operator=(const ScopedDataDirectory &) = delete;

    const std::filesystem::path &root() const
    {
        return root_;
    }

  private:
    std::filesystem::path root_;
    std::wstring previous_;
    bool had_previous_ = false;
};

// 查询侧把「文件存在」直接当 ready（落位只发生在校验之后），写几个字节即可驱动同一条判定。
void SeedModelFile()
{
    std::error_code ec;
    std::filesystem::create_directories(lattice_model::ModelFile().parent_path(), ec);
    REQUIRE(!ec);
    std::ofstream output(lattice_model::ModelFile(), std::ios::binary | std::ios::trunc);
    REQUIRE(static_cast<bool>(output));
    output << "kenlm";
}

// 模拟 Server 的只读映射：kenlm 打开文件时不带 FILE_SHARE_DELETE，文件因此删不掉。
class HeldFile
{
  public:
    explicit HeldFile(const std::filesystem::path &file)
        : handle_(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr))
    {
        REQUIRE(handle_ != INVALID_HANDLE_VALUE);
    }
    ~HeldFile()
    {
        Release();
    }
    HeldFile(const HeldFile &) = delete;
    HeldFile &operator=(const HeldFile &) = delete;

    void Release()
    {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }

  private:
    HANDLE handle_;
};
} // namespace

TEST_CASE(lattice_model_lives_under_data_directory_models)
{
    ScopedDataDirectory env;
    REQUIRE(lattice_model::ModelFile() == env.root() / L"models" / L"language-model" / L"sc.lm");
}

TEST_CASE(lattice_model_path_resolves_only_after_download)
{
    ScopedDataDirectory env;
    REQUIRE(ResolveLatticeLanguageModelPath().empty());
    REQUIRE(lattice_model::GetModelStatus().state == "absent");

    SeedModelFile();
    const std::string path = ResolveLatticeLanguageModelPath();
    REQUIRE(!path.empty());
    // 数据目录可能在非 ASCII 的用户目录下：解析结果是 UTF-8，按 UTF-8 转回来必须是同一个文件。
    REQUIRE(metasequoia::path_from_utf8(path.c_str()) == lattice_model::ModelFile());
    REQUIRE(lattice_model::GetModelStatus().state == "ready");
}

TEST_CASE(lattice_model_verification_rejects_mismatched_bytes)
{
    ScopedDataDirectory env;
    const std::filesystem::path wrong_size = env.root() / L"short.lm";
    {
        std::ofstream output(wrong_size, std::ios::binary | std::ios::trunc);
        output << "not a model";
    }
    std::string error;
    REQUIRE(!lattice_model::VerifyModelFile(wrong_size, error));
    REQUIRE(!error.empty());

    // 字节数对上但内容不对，必须由校验和拦下。
    const std::filesystem::path wrong_bytes = env.root() / L"zeros.lm";
    {
        std::ofstream output(wrong_bytes, std::ios::binary | std::ios::trunc);
    }
    std::filesystem::resize_file(wrong_bytes, 34736327);
    error.clear();
    REQUIRE(!lattice_model::VerifyModelFile(wrong_bytes, error));
    REQUIRE(error.find("校验和") != std::string::npos);

    REQUIRE(!lattice_model::ImportModel(env.root() / L"missing.lm"));
}

TEST_CASE(lattice_model_delete_returns_to_absent)
{
    ScopedDataDirectory env;
    SeedModelFile();
    REQUIRE(lattice_model::GetModelStatus().state == "ready");
    REQUIRE(lattice_model::DeleteModel());
    REQUIRE(lattice_model::GetModelStatus().state == "absent");
    REQUIRE(!lattice_model::GetModelStatus().delete_pending);
    REQUIRE(ResolveLatticeLanguageModelPath().empty());
    // 删除是幂等的。
    REQUIRE(lattice_model::DeleteModel());
}

// macOS：打开着（被映射着）的文件照样能删——已有的映射继续读旧 inode，目录项立即消失。所以没有
// 「待重启再删」这一步：删除直接生效，状态立刻回到未下载，也不留删除标记。参考实现的同名用例验证的
// 是 Windows 上 FILE_SHARE_DELETE 缺席时的延迟删除。
TEST_CASE(lattice_model_delete_while_in_use_takes_effect_immediately_on_macos)
{
    ScopedDataDirectory env;
    SeedModelFile();
    HeldFile held(lattice_model::ModelFile());

    REQUIRE(lattice_model::DeleteModel());
    REQUIRE(!std::filesystem::exists(lattice_model::ModelFile()));
    const auto status = lattice_model::GetModelStatus();
    REQUIRE(status.state == "absent");
    REQUIRE(!status.delete_pending);
    REQUIRE(ResolveLatticeLanguageModelPath().empty());

    held.Release();
    REQUIRE(ResolveLatticeLanguageModelPath().empty());
    REQUIRE(lattice_model::GetModelStatus().state == "absent");
}

TEST_CASE(lattice_model_source_is_the_pinned_release_asset)
{
    REQUIRE(lattice_model::SourceUrl() ==
            "https://github.com/metasequoiaime/chinese-ime-lm/releases/download/language-model-libime-20260629/sc.lm");
}
