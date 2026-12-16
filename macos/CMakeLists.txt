# macOS 输入法前端与 app bundle。负责人：input-pipeline（见 docs/PORTING.md）。
#
#   msime_tip_core      参考实现 windows/src（TSF 文本服务）的移植，纯 C++，与 IMK 无关（测试直接链接它）
#   msime_imk           IMK 胶水（IMKInputController、NSEvent → 按键、IMKTextInput 客户端、菜单），ObjC++
#   MetasequoiaIME      输入法 app（IMKServer + 进程内 server），产物 MetasequoiaIME.app
#   msime-input-source  注册 / 启用 / 列出输入源的命令行工具（scripts/install.sh 用）

set(MSIME_MACOS_DIR ${CMAKE_CURRENT_SOURCE_DIR})

add_library(msime_tip_core STATIC
    src/core/composition_engine.cpp
    src/core/key_input.cpp
    src/core/secure_input.cpp
    src/core/stats_collector.cpp
    src/core/text_service.cpp
    src/core/text_service_handlers.cpp
    src/core/text_service_keys.cpp
    src/core/zhuyin_input.cpp
    src/core/tip_config.cpp
    src/core/tip_globals.cpp
    src/core/tip_log.cpp
)
target_include_directories(msime_tip_core PUBLIC ${MSIME_MACOS_DIR}/src/core ${MSIME_MACOS_DIR}/src)
# server 的头（ipc/inproc_transport.h）与 engine/contracts 经 msime_server_ipc → msime_server_core 带进来。
target_link_libraries(msime_tip_core PUBLIC msime_server_ipc msimeui "-framework Carbon" "-framework CoreFoundation")
target_compile_options(msime_tip_core PRIVATE -Wno-nonportable-include-path)
# server-core 的 update_check 引用设置模块（msime_settings）的下载函数；那个目标出现之前用临时实现。
if(NOT TARGET msime_settings)
    add_library(msime_update_download_stub STATIC ${MSIME_MACOS_DIR}/src/app/update_download_stub.cpp)
    target_link_libraries(msime_update_download_stub PUBLIC msime_server_core)
    target_compile_options(msime_update_download_stub PRIVATE -Wno-nonportable-include-path)
    target_link_libraries(msime_tip_core PUBLIC msime_update_download_stub)
endif()

include(${CMAKE_CURRENT_SOURCE_DIR}/app.cmake OPTIONAL)
