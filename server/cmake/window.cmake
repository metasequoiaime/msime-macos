# msime_server_window：server/src/window（候选窗、悬浮工具栏、托盘菜单、光标状态提示、小窗口管理、候选皮肤绘制）。
# 负责人：window（见 docs/PORTING.md）。
#
# 参考实现里这些文件编进 MetasequoiaImeServer.exe，宿主是 Win32 HWND + Direct2D；macOS 上宿主是 msimeui 的
# 非激活 NSPanel（ui/include/msimeui/mac/HostWindow.h），绘制走 msimeui/apple（CoreGraphics / CoreText）。
# 平台差异集中在 window/mac/ 下的 ObjC++ 胶水（屏幕、前台 app、全局鼠标监视、AX 光标兜底、Caps Lock），
# 业务文件只在调用点改写。window_bridge_mac.h 的 ImeWindowPostMessage / ImeWindowIsWindow / CreateImeWindows /
# DestroyImeWindows 由 window/ime_windows.cpp 实现（替代 input-pipeline 的临时 window_stub_mac.cpp）。

set(MSIME_SERVER_WINDOW_SOURCES
    window/candidate_presenter.cpp
    window/candidate_skin_layers.cpp
    window/candidate_skin_overlay.cpp
    window/candidate_skin_palette.cpp
    window/candidate_skin_scene.cpp
    window/candidate_skin_tokens.cpp
    window/caret_fallback.cpp
    window/caret_state_indicator.cpp
    window/floating_toolbar_image_layout.cpp
    window/floating_toolbar_presenter.cpp
    window/floating_toolbar_skin.cpp
    window/ime_windows.cpp
    window/ime_windows_candidate.cpp
    window/ime_windows_menu.cpp
    window/ime_windows_toolbar.cpp
    window/small_windows.cpp
    window/tray_menu_presenter.cpp
    window/window_hook.cpp
    window/mac/window_platform_mac.mm
)
list(TRANSFORM MSIME_SERVER_WINDOW_SOURCES PREPEND ${MSIME_SERVER_DIR}/src/)

add_library(msime_server_window STATIC ${MSIME_SERVER_WINDOW_SOURCES})
target_link_libraries(msime_server_window PUBLIC msime_server_core msimeui
    "-framework AppKit" "-framework ApplicationServices" "-framework CoreGraphics" "-framework Carbon")
target_compile_options(msime_server_window PRIVATE -Wno-nonportable-include-path
    $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)

# 冒烟工具：建出四个小窗口、喂一页候选、检查已绘制回声并把窗口渲染成 PNG（见 window/mac/window_smoke_main.mm）。
# 链接整条 server 链路（ipc → window → core …）；update_check 依赖的设置下载函数由 msime_settings 提供，
# 那个目标在 window.cmake 之后才定义，所以推迟到目录末尾再链接。
add_executable(msime_window_smoke ${MSIME_SERVER_DIR}/src/window/mac/window_smoke_main.mm)
target_link_libraries(msime_window_smoke PRIVATE msime_server_ipc msime_server_window)
target_compile_options(msime_window_smoke PRIVATE -Wno-nonportable-include-path -fobjc-arc)
set_target_properties(msime_window_smoke PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
function(msime_window_smoke_link_late_targets)
    if(TARGET msime_settings)
        target_link_libraries(msime_window_smoke PRIVATE msime_settings)
    elseif(EXISTS ${MSIME_REPO_ROOT}/macos/src/app/update_download_stub.cpp)
        target_sources(msime_window_smoke PRIVATE ${MSIME_REPO_ROOT}/macos/src/app/update_download_stub.cpp)
    endif()
endfunction()
cmake_language(DEFER CALL msime_window_smoke_link_late_targets)
