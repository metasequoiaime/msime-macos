# msime_server_core：server 的非界面核心（config、utils、log、conversion、english、mixed、cloud、ai、
# clipboard、statistics、skin、settings 下的非界面模块）。负责人：server-core（见 docs/PORTING.md）。
#
# 对应参考实现 server/CMakeLists.txt 里 SRC_FILES 与 MetasequoiaImeSettings 共用的那部分源文件、
# OpenCC / cpp-pinyin 两个 vendor 依赖、出厂皮肤清单与版本头的生成，以及两个命令行工具
# MetasequoiaImeDictionaryReplay、MetasequoiaImeDictionaryBuild。

set(MSIME_SERVER_SRC_DIR ${MSIME_SERVER_DIR}/src)
set(MSIME_GENERATED_DIR ${CMAKE_BINARY_DIR}/generated)
# 运行时资源（OpenCC 字典、cpp-pinyin 词典）落到这里；测试可执行文件也输出到这个目录，
# 按参考实现的「exe 旁边的 assets/opencc、dict」规则找资源。app bundle 由 macos/ 拷进
# Contents/Resources（见 platform/mac/app_paths.h 的 ResourceDirectory）。
set(MSIME_SERVER_RUNTIME_DIR ${CMAKE_BINARY_DIR}/bin)

# ---------------------------------------------------------------------------------------------------
# 版本头：参考实现从仓库根的 version.txt 读；本仓以顶层 project() 的版本为准。
set(MSIME_PRODUCT_VERSION_OVERRIDE "" CACHE STRING "Product version to embed (defaults to the project version)")
if(MSIME_PRODUCT_VERSION_OVERRIDE)
    set(MSIME_PRODUCT_VERSION "${MSIME_PRODUCT_VERSION_OVERRIDE}")
else()
    set(MSIME_PRODUCT_VERSION "${PROJECT_VERSION}")
endif()
if(NOT MSIME_PRODUCT_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+(-[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "Invalid product version: '${MSIME_PRODUCT_VERSION}'")
endif()
configure_file(${MSIME_SERVER_SRC_DIR}/msime_version.h.in ${MSIME_GENERATED_DIR}/msime_version.h @ONLY)

# 参考实现按 vcpkg 的布局写 #include <toml++/toml.h>；third_party/tomlplusplus 只有单头文件
# toml.hpp，这里生成一个同名转发头。
file(MAKE_DIRECTORY ${MSIME_GENERATED_DIR}/toml++)
if(NOT EXISTS ${MSIME_GENERATED_DIR}/toml++/toml.h)
    file(WRITE ${MSIME_GENERATED_DIR}/toml++/toml.h "#pragma once\n#include <toml.hpp>\n")
endif()

# 内置皮肤的出厂清单编进程序（与参考实现同一份 MSIME_FACTORY_SKIN_IDS）。
set(MSIME_FACTORY_SKIN_IDS fluent wechat wechat_scroll graphite willow_green autumn_osmanthus microsoft canvas)
set(_msime_factory_skins "")
foreach(_skin_id IN LISTS MSIME_FACTORY_SKIN_IDS)
    set(_skin_manifest "${MSIME_REPO_ROOT}/skins/default/${_skin_id}/skin.toml")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_skin_manifest}")
    file(READ "${_skin_manifest}" _skin_text)
    string(APPEND _msime_factory_skins "{\"${_skin_id}\", R\"msimeskin(${_skin_text})msimeskin\"},\n")
endforeach()
set(_msime_factory_skins_file "${MSIME_GENERATED_DIR}/builtin_skin_manifests.inc")
set(_msime_factory_skins_old "")
if(EXISTS "${_msime_factory_skins_file}")
    file(READ "${_msime_factory_skins_file}" _msime_factory_skins_old)
endif()
if(NOT _msime_factory_skins_old STREQUAL _msime_factory_skins)
    file(WRITE "${_msime_factory_skins_file}" "${_msime_factory_skins}")
endif()

# 系统自带的 libcurl / zlib（SDK 里的 .tbd），不用 Homebrew 的。
find_package(CURL REQUIRED)
find_package(ZLIB REQUIRED)

# ---------------------------------------------------------------------------------------------------
# vendor：OpenCC（静态库 + 构建期生成 .ocd2 字典）与 cpp-pinyin（静态库 + res/dict 词典）。
if(NOT TARGET OpenCC::OpenCC)
    set(_msime_saved_build_testing "${BUILD_TESTING}")
    set(_msime_saved_shared_libs "${BUILD_SHARED_LIBS}")
    set(BUILD_TESTING OFF)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(ENABLE_GTEST OFF CACHE BOOL "" FORCE)
    set(ENABLE_BENCHMARK OFF CACHE BOOL "" FORCE)
    set(BUILD_PYTHON OFF CACHE BOOL "" FORCE)
    set(BUILD_DOCUMENTATION OFF CACHE BOOL "" FORCE)
    set(BUILD_OPENCC_JIEBA_PLUGIN OFF CACHE BOOL "" FORCE)
    set(OPENCC_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory(${MSIME_VENDOR_DIR}/opencc ${CMAKE_BINARY_DIR}/opencc EXCLUDE_FROM_ALL)

    set(CPP_PINYIN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(CPP_PINYIN_INSTALL OFF CACHE BOOL "" FORCE)
    add_subdirectory(${MSIME_VENDOR_DIR}/cpp-pinyin ${CMAKE_BINARY_DIR}/cpp-pinyin EXCLUDE_FROM_ALL)
    set(BUILD_TESTING "${_msime_saved_build_testing}")
    set(BUILD_SHARED_LIBS "${_msime_saved_shared_libs}")
endif()

# engine/voice（MetasequoiaIme::Voice）：settings/api_credential_test 用它的润色请求协议。与 voice.cmake
# 同样的写法，谁先 include 谁加；目录名一致，后来的一方看到目标已存在就跳过。
if(NOT TARGET MetasequoiaIme::Voice)
    add_subdirectory(${MSIME_ENGINE_DIR}/voice ${CMAKE_BINARY_DIR}/engine-voice)
endif()

# OpenCC 配置与它们引用的字典（与参考实现 MSIME_OPENCC_RUNTIME_FILES 同一份清单）。
set(MSIME_OPENCC_RUNTIME_FILES
    ${MSIME_VENDOR_DIR}/opencc/data/config/s2t.json
    ${MSIME_VENDOR_DIR}/opencc/data/config/t2tw.json
    ${MSIME_VENDOR_DIR}/opencc/data/config/t2hk.json
    ${CMAKE_BINARY_DIR}/opencc/data/CJK_Compatibility_Ideographs.ocd2
    ${CMAKE_BINARY_DIR}/opencc/data/STCharacters.ocd2
    ${CMAKE_BINARY_DIR}/opencc/data/STPhrases.ocd2
    ${CMAKE_BINARY_DIR}/opencc/data/STPhrases_GeneratedFromRegionalPhrases.ocd2
    ${MSIME_VENDOR_DIR}/opencc/data/config/t2s.json
    ${CMAKE_BINARY_DIR}/opencc/data/TSCharacters.ocd2
    ${CMAKE_BINARY_DIR}/opencc/data/TSCharactersExt.ocd2
    ${CMAKE_BINARY_DIR}/opencc/data/TSPhrases.ocd2
    ${CMAKE_BINARY_DIR}/opencc/data/TWVariants.ocd2
    ${CMAKE_BINARY_DIR}/opencc/data/TWVariantsPhrases.ocd2
    ${CMAKE_BINARY_DIR}/opencc/data/HKVariants.ocd2
    ${CMAKE_BINARY_DIR}/opencc/data/HKVariantsPhrases.ocd2
)
set(MSIME_OPENCC_RUNTIME_FILES ${MSIME_OPENCC_RUNTIME_FILES} CACHE INTERNAL "OpenCC files shipped under assets/opencc")
set(MSIME_CPP_PINYIN_DICT_DIR ${MSIME_VENDOR_DIR}/cpp-pinyin/res/dict CACHE INTERNAL "cpp-pinyin dictionaries shipped as dict/")

# 把运行时资源拷到 ${MSIME_SERVER_RUNTIME_DIR}：assets/opencc/*、dict/*。app bundle 组装时
# 用同两个变量拷进 Contents/Resources。
add_custom_target(msime_server_runtime_assets
    COMMAND ${CMAKE_COMMAND} -E make_directory ${MSIME_SERVER_RUNTIME_DIR}/assets/opencc
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_OPENCC_RUNTIME_FILES} ${MSIME_SERVER_RUNTIME_DIR}/assets/opencc
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_CPP_PINYIN_DICT_DIR} ${MSIME_SERVER_RUNTIME_DIR}/dict
    COMMENT "Copying OpenCC dictionaries and cpp-pinyin dict next to the server binaries"
    VERBATIM)
add_dependencies(msime_server_runtime_assets Dictionaries)

# ---------------------------------------------------------------------------------------------------
# 公共编译设置：参考实现在 server/CMakeLists.txt 里用目录级 include_directories / add_definitions，
# 这里收进一个 INTERFACE 目标，其他 server 片段（ipc、window……）也可以直接链接它。
if(NOT TARGET msime_server_common)
    add_library(msime_server_common INTERFACE)
    target_include_directories(msime_server_common INTERFACE
        ${MSIME_SERVER_DIR}
        ${MSIME_SERVER_SRC_DIR}
        ${MSIME_REPO_ROOT}
        ${MSIME_VENDOR_DIR}
        ${MSIME_ENGINE_DIR}/utfcpp/source
        ${MSIME_GENERATED_DIR})
    target_compile_definitions(msime_server_common INTERFACE FANY_DEBUG=1)
    # 参考实现混用 <Windows.h> / <windows.h>（Windows 不分大小写）；winshim 只有 windows.h。
    target_compile_options(msime_server_common INTERFACE -Wno-nonportable-include-path)
    target_compile_features(msime_server_common INTERFACE cxx_std_17)
    target_link_libraries(msime_server_common INTERFACE
        msime_winshim
        msime_platform
        MetasequoiaIme::Engine
        Boost::headers
        fmt::fmt-header-only
        spdlog::spdlog_header_only
        tomlplusplus::tomlplusplus
        nlohmann_json::nlohmann_json)
endif()

set(MSIME_SERVER_CORE_SOURCES
    # ai
    ai/ai_assistant.cpp
    ai/ai_assistant_cache.cpp
    ai/ai_assistant_cache_key.cpp
    ai/ai_assistant_reply.cpp
    ai/ai_assistant_request.cpp
    ai/ai_provider_store.cpp
    ai/chat_completions.cpp
    ai/jev_client.cpp
    # clipboard
    clipboard/clipboard_history.cpp
    # cloud
    cloud/ai_translation.cpp
    cloud/aliyun_mt.cpp
    cloud/bilibili_translation.cpp
    cloud/cloud_ime.cpp
    cloud/cloud_translation.cpp
    cloud/custom_translation.cpp
    cloud/niutrans_translation.cpp
    cloud/tencent_tmt.cpp
    cloud/translation_gloss.cpp
    # config
    config/credential_protection.cpp
    config/ime_config.cpp
    config/ime_config_appearance.cpp
    config/ime_config_credentials.cpp
    config/ime_config_fonts.cpp
    config/ime_config_general.cpp
    config/ime_config_input.cpp
    config/ime_config_keys.cpp
    config/ime_config_services.cpp
    config/ime_config_shuangpin.cpp
    config/ime_config_sync.cpp
    config/ime_config_template.cpp
    config/ime_config_theme.cpp
    config/ime_config_toml.cpp
    config/ime_config_toolbar.cpp
    config/ime_config_write.cpp
    # conversion
    conversion/chinese_converter.cpp
    conversion/traditional_spelling_index.cpp
    # english / mixed
    english/english_ime.cpp
    mixed/mixed_candidates.cpp
    # log
    log/candidate_diag_log.cpp
    log/diagnostic_log_naming.cpp
    log/fanylog.cpp
    # settings（非界面）
    settings/api_credential_test.cpp
    settings/collocation_model.cpp
    settings/default_input_method.cpp
    settings/dictionary_manager.cpp
    settings/dictionary_packs.cpp
    settings/foreign_dictionary.cpp
    settings/dictionary_validation.cpp
    settings/input_method_install.cpp
    settings/lattice_model.cpp
    settings/model_download.cpp
    settings/neural_model.cpp
    settings/settings_launcher.cpp
    settings/update_channel.cpp
    settings/local_asr_download.cpp
    settings/update_check.cpp
    settings/remote_store_common.cpp
    settings/remote_store_s3.cpp
    settings/remote_store_webdav.cpp
    settings/sync_merge.cpp
    settings/sync_service.cpp
    settings/user_data_backup.cpp
    settings/zip_archive.cpp
    # skin
    skin/candidate_skin_catalog.cpp
    # statistics
    statistics/stats_aggregate.cpp
    statistics/stats_candidate_capture.cpp
    statistics/stats_frames.cpp
    statistics/stats_overview.cpp
    statistics/stats_pipe.cpp
    statistics/stats_store.cpp
    # utils
    utils/boost_json_src.cpp
    utils/candidate_size_estimator.cpp
    utils/common_utils.cpp
    utils/hanzi_pinyin.cpp
    utils/http_client.cpp
    utils/dr_dict_lookup.cpp
    utils/dr_dict_dock.cpp
    utils/ime_paths.cpp
    utils/ime_utils.cpp
    utils/network_proxy.cpp
    utils/process_priority.cpp
    utils/serial_task_runner.cpp
    utils/shuangpin_preedit_display.cpp
    utils/surface_theme_config.cpp
    utils/thread_priority.cpp
    utils/window_utils.cpp
)
list(TRANSFORM MSIME_SERVER_CORE_SOURCES PREPEND ${MSIME_SERVER_SRC_DIR}/)

# Build the LibIME decoder with the same deployment target as the input method.
# Homebrew archives may require a newer macOS even when linked statically.
include(FetchContent)
FetchContent_Declare(msime_zstd
    URL https://codeload.github.com/facebook/zstd/tar.gz/refs/tags/v1.5.7
    URL_HASH SHA256=37d7284556b20954e56e1ca85b80226768902e2edabd3b649e9e72c0c9012ee3
    SOURCE_SUBDIR build/cmake)
set(ZSTD_BUILD_SHARED OFF CACHE BOOL "Build shared zstd")
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "Build zstd tests")
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "Build zstd tools")
set(ZSTD_BUILD_COMPRESSION OFF CACHE BOOL "Build zstd encoder")
set(ZSTD_BUILD_DICTBUILDER OFF CACHE BOOL "Build zstd dictionary trainer")
FetchContent_MakeAvailable(msime_zstd)
add_library(msime_server_core STATIC ${MSIME_SERVER_CORE_SOURCES})
target_link_libraries(msime_server_core PRIVATE libzstd_static)
target_link_libraries(msime_server_core
    PUBLIC
        msime_server_common
        OpenCC::OpenCC
        cpp-pinyin::cpp-pinyin
        MetasequoiaIme::Voice
        SQLite::SQLite3
        CURL::libcurl
        ZLIB::ZLIB
        Threads::Threads
        # settings/sync_service.cpp 取「电脑名称」（SCDynamicStoreCopyComputerName）。
        "-framework SystemConfiguration")
add_dependencies(msime_server_core msime_server_runtime_assets)
# 与参考实现 server/CMakeLists.txt 一样按 C++17 编：path::u8string() 返回 std::string 等行为原样保留。
set(MSIME_SERVER_CORE_CXX_STANDARD 17)
set_target_properties(msime_server_core PROPERTIES CXX_STANDARD ${MSIME_SERVER_CORE_CXX_STANDARD})

# ---------------------------------------------------------------------------------------------------
# 命令行工具：用户词典回放、安装期词库构建。
add_executable(MetasequoiaImeDictionaryReplay ${MSIME_SERVER_SRC_DIR}/user-dictionary-replay/main.cpp)
target_link_libraries(MetasequoiaImeDictionaryReplay PRIVATE msime_server_common SQLite::SQLite3)
set_target_properties(MetasequoiaImeDictionaryReplay PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${MSIME_SERVER_RUNTIME_DIR}
    CXX_STANDARD 17)

add_executable(MetasequoiaImeDictionaryBuild ${MSIME_SERVER_SRC_DIR}/dictionary-build/main.cpp)
target_link_libraries(MetasequoiaImeDictionaryBuild PRIVATE msime_server_common SQLite::SQLite3)
set_target_properties(MetasequoiaImeDictionaryBuild PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${MSIME_SERVER_RUNTIME_DIR}
    CXX_STANDARD 17)
