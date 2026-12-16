# msime_panels：表情面板、手写板、屏幕键盘。负责人：panels（见 docs/PORTING.md）。
#
# 参考实现里这三个是独立 exe（MetasequoiaImeEmojiPanel / HandwritingPanel / KeyboardPanel）；macOS 上它们
# 编成静态库，在输入法进程里作为非激活 NSPanel 运行（server/src/panels/panel_host_mac.*），经
# settings/settings_launcher.h 的 SetInProcessPanelHandlers 注册，文字经输入法的活动客户端上屏。
# 参考实现的 .rc / resource.h 不参与编译。

if(NOT TARGET msimeui OR NOT TARGET msime_server_core)
    return()
endif()

set(_panels_src ${MSIME_SERVER_DIR}/src)
add_library(msime_panels STATIC
    ${_panels_src}/panels/panel_host_mac.mm
    # 表情面板
    ${_panels_src}/emoji-panel/main.cpp
    ${_panels_src}/emoji-panel/EmojiPanel.cpp
    ${_panels_src}/emoji-panel/emoji_panel_icons.cpp
    ${_panels_src}/emoji-panel/mac/emoji_panel_splash_mac.cpp
    ${_panels_src}/emoji-panel/svg_path_geometry.cpp
    # 手写板（识别器：Vision 文字识别）
    ${_panels_src}/handwriting-panel/main.cpp
    ${_panels_src}/handwriting-panel/HandwritingPanel.cpp
    ${_panels_src}/handwriting-panel/mac/handwriting_recognizer_mac.mm
    # 屏幕键盘
    ${_panels_src}/keyboard-panel/main.cpp
    ${_panels_src}/keyboard-panel/KeyboardPanel.cpp
)
target_include_directories(msime_panels PRIVATE ${_panels_src} ${MSIME_REPO_ROOT} ${MSIME_REPO_ROOT}/platform/mac)
target_compile_features(msime_panels PUBLIC cxx_std_20)
target_compile_options(msime_panels PRIVATE -Wno-nonportable-include-path $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
target_link_libraries(msime_panels
    PUBLIC
        msimeui
        msime_server_core
        SQLite::SQLite3
        "-framework AppKit"
        "-framework ApplicationServices"
        "-framework Vision")

# 进程内宿主要调 ipc 的 GetActivePipeClient / SendToTsfWorkerThreadClientViaNamedpipe（msime_server_ipc），
# 并要链进输入法 app。两个目标都在本片段之后才创建（ipc.cmake 已在前面，但 macos/ 在 server/ 之后），
# 推迟到顶层目录处理完再连：输入法 app 以 -ObjC 链接，panel_host_mac.mm 里的 +load 会自动注册面板。
function(msime_panels_link_late_targets)
    if(TARGET msime_server_ipc)
        target_link_libraries(msime_panels PUBLIC msime_server_ipc)
    endif()
    if(TARGET MetasequoiaIME)
        target_link_libraries(MetasequoiaIME PRIVATE msime_panels)
    endif()
endfunction()
cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL msime_panels_link_late_targets)

# 截图核对用的小工具：在一个独立 app 里依次打开三个面板，把窗口内容渲染成 PNG（不需要屏幕录制权限）。
if(BUILD_TESTING)
    add_executable(msime_panels_snapshot MACOSX_BUNDLE ${_panels_src}/panels/panels_snapshot_main.mm)
    target_include_directories(msime_panels_snapshot PRIVATE ${_panels_src} ${MSIME_REPO_ROOT})
    target_compile_options(msime_panels_snapshot PRIVATE -fobjc-arc -Wno-nonportable-include-path)
    target_link_libraries(msime_panels_snapshot PRIVATE msime_panels)
    if(TARGET msime_server_ipc)
        target_link_libraries(msime_panels_snapshot PRIVATE msime_server_ipc)
    endif()
endif()
