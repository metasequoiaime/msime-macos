# MetasequoiaImeSettings.app：设置窗口（参考实现的 MetasequoiaImeSettings.exe，Win32 + msimeui）。
# 负责人：settings（见 docs/PORTING.md）。页面分两人移植：本文件列 A 部分（外壳、公共设施与一半页面），
# B 部分的页面由 settings_pages_b.cmake 追加到 MSIME_SETTINGS_PAGES_B_SOURCES。
#
# 另有静态库 msime_settings：native_settings_update_download.cpp。参考实现里它同时编进 Server（后台下载
# 更新）与设置程序；macOS 上 server-core 的 update_check 引用它，所以挂到 msime_server_core 的链接接口上。

set(MSIME_SETTINGS_SRC_DIR ${MSIME_SERVER_DIR}/src/settings)

# ---- msime_settings：输入法进程与设置 app 共用的更新包下载 ---------------------------------------------
add_library(msime_settings STATIC ${MSIME_SETTINGS_SRC_DIR}/native/native_settings_update_download.cpp)
target_link_libraries(msime_settings PUBLIC msime_server_core)
# 与参考实现、msime_server_core 一样按 C++17 编（path::u8string() 返回 std::string 等行为原样）。
set_target_properties(msime_settings PROPERTIES CXX_STANDARD 17)
# update_check.cpp（msime_server_core）→ update_download（msime_settings）。静态库互相引用，CMake 会重复链接。
target_link_libraries(msime_server_core INTERFACE msime_settings)

if(NOT TARGET msimeui)
    message(STATUS "settings: msimeui 目标不存在，跳过 MetasequoiaImeSettings.app")
    return()
endif()

# ---- MetasequoiaImeSettings.app ------------------------------------------------------------------------
set(MSIME_SETTINGS_SOURCES
    settings/settings_app.cpp
    settings/mac/settings_app_mac.mm
    settings/mac/settings_dialogs_mac.mm
    settings/native/native_settings_bindings.cpp
    settings/native/native_color_picker.cpp
    settings/native/native_settings_controls.cpp
    settings/native/native_settings_model.cpp
    settings/native/native_settings_search.cpp
    settings/native/native_settings_search_field.cpp
    settings/native/native_settings_pill.cpp
    settings/native/native_settings_theme.cpp
    settings/native/native_settings_traditional.cpp
    settings/native/native_settings_window.cpp
    settings/native/native_page_about.cpp
    settings/native/native_page_advanced.cpp
    settings/native/native_page_ai.cpp
    settings/native/native_page_appearance.cpp
    settings/native/native_page_dictionary.cpp
    settings/native/native_page_dictionary_panel.cpp
    settings/native/native_page_feedback.cpp
    settings/native/native_page_floating_toolbar.cpp
    settings/native/native_page_handwriting.cpp
    settings/native/native_page_screenkb.cpp
    settings/native/native_page_sync.cpp
    # 皮肤预览与候选窗共用同一套场景与皮肤解析，画出来的才一模一样（与参考实现同一份清单）。
    window/candidate_skin_layers.cpp
    window/candidate_skin_overlay.cpp
    window/candidate_skin_palette.cpp
    window/candidate_skin_scene.cpp
    window/candidate_skin_tokens.cpp
    window/floating_toolbar_image_layout.cpp
    window/floating_toolbar_skin.cpp
)
list(TRANSFORM MSIME_SETTINGS_SOURCES PREPEND ${MSIME_SERVER_DIR}/src/)

set(MSIME_SETTINGS_PAGES_B_SOURCES "")
include(${CMAKE_CURRENT_LIST_DIR}/settings_pages_b.cmake OPTIONAL)

set(MSIME_SETTINGS_INFO_PLIST ${CMAKE_CURRENT_BINARY_DIR}/MetasequoiaImeSettings-Info.plist)
configure_file(${MSIME_SERVER_DIR}/src/settings/mac/Info.plist.in ${MSIME_SETTINGS_INFO_PLIST} @ONLY)

add_executable(MetasequoiaImeSettings MACOSX_BUNDLE ${MSIME_SETTINGS_SOURCES} ${MSIME_SETTINGS_PAGES_B_SOURCES})
set_target_properties(MetasequoiaImeSettings PROPERTIES
    # msimeui 的头文件用到 C++20（requires 子句），设置 app 只能按 C++20 编；参考实现按 C++17 写的
    # path::u8string() 在调用点改成 path::string()（macOS 的路径本来就是 UTF-8）。
    CXX_STANDARD 20
    OBJCXX_STANDARD 20
    OUTPUT_NAME MetasequoiaImeSettings
    MACOSX_BUNDLE_INFO_PLIST ${MSIME_SETTINGS_INFO_PLIST}
    MACOSX_BUNDLE_GUI_IDENTIFIER com.metasequoiaime.MetasequoiaImeSettings
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/app)
set_property(TARGET MetasequoiaImeSettings APPEND PROPERTY LINK_DEPENDS
    "${MSIME_SERVER_DIR}/assets/settings/msime-settings-icon.png")
target_link_libraries(MetasequoiaImeSettings PRIVATE msime_server_core msime_settings msimeui
    "-framework AppKit")
if(TARGET msime_voice)
    # voice-input/voice_providers.cpp（语音页的服务商清单、凭证测试）在 msime_voice 里。只取链接
    # （它的编译选项与设置 app 无关）。
    target_link_libraries(MetasequoiaImeSettings PRIVATE $<LINK_ONLY:msime_voice>)
endif()
target_compile_options(MetasequoiaImeSettings PRIVATE -Wno-nonportable-include-path
    $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
if(TARGET msime_server_runtime_assets)
    add_dependencies(MetasequoiaImeSettings msime_server_runtime_assets)
endif()

# Contents/Resources：设置页的图片（assets/settings）、OpenCC 与 cpp-pinyin（导入词库标注拼音用）、
# msimeui 的分词词表（Cmd+Backspace）、出厂皮肤（皮肤页预览）。
set(_msime_settings_res $<TARGET_BUNDLE_CONTENT_DIR:MetasequoiaImeSettings>/Resources)
# Dock / 应用切换器读取本地化的应用名；设置窗口的 Dock 提示必须是「水杉输入法」。
set(MSIME_SETTINGS_LOCALIZED_NAMES
    "${MSIME_SERVER_DIR}/src/settings/mac/resources/en.lproj/InfoPlist.strings"
    "${MSIME_SERVER_DIR}/src/settings/mac/resources/zh_CN.lproj/InfoPlist.strings"
    "${MSIME_SERVER_DIR}/src/settings/mac/resources/zh-Hans.lproj/InfoPlist.strings")
set_property(TARGET MetasequoiaImeSettings APPEND PROPERTY LINK_DEPENDS ${MSIME_SETTINGS_LOCALIZED_NAMES})
add_custom_command(TARGET MetasequoiaImeSettings POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_msime_settings_res} ${_msime_settings_res}/assets/settings ${_msime_settings_res}/assets/opencc
    COMMAND sips -z 512 512 -s format icns ${MSIME_SERVER_DIR}/assets/settings/msime-settings-icon.png --out ${_msime_settings_res}/msime.icns
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_SERVER_DIR}/assets/settings ${_msime_settings_res}/assets/settings
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_SERVER_DIR}/src/settings/mac/resources ${_msime_settings_res}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_REPO_ROOT}/resources/local-asr-models.json ${_msime_settings_res}/local-asr-models.json
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_REPO_ROOT}/resources/voice-models ${_msime_settings_res}/voice-models
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_REPO_ROOT}/ui/assets/dict.txt ${_msime_settings_res}/assets
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_OPENCC_RUNTIME_FILES} ${_msime_settings_res}/assets/opencc
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_CPP_PINYIN_DICT_DIR} ${_msime_settings_res}/dict
    VERBATIM)
