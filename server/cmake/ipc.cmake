# msime_server_ipc：server 的输入链路（ipc/、global/、defines/、session/、进程内传输与服务启动 main.cpp）。
# 负责人：input-pipeline（见 docs/PORTING.md）。
#
# 参考实现里这些文件编进 MetasequoiaImeServer.exe，经命名管道与 TSF DLL 通信；macOS 上它们和 IMK 前端
# 在同一个进程里，传输换成 ipc/inproc_transport.h。

set(MSIME_SERVER_IPC_SOURCES
    ipc/inproc_transport.cpp
    ipc/ipc.cpp
    ipc/event_listener.cpp
    ipc/event_listener_async_candidates.cpp
    ipc/event_listener_candidates.cpp
    ipc/event_listener_keys.cpp
    ipc/event_listener_pipes.cpp
    ipc/event_listener_selection.cpp
    ipc/event_listener_task_class.cpp
    ipc/event_listener_worker.cpp
    ipc/voice_control_dispatch.cpp
    session/engine_input_session.cpp
    session/input_cadence.cpp
    session/model_path_cache.cpp
    session/session_factory.cpp
    main.cpp
)
list(TRANSFORM MSIME_SERVER_IPC_SOURCES PREPEND ${MSIME_SERVER_DIR}/src/)

add_library(msime_server_ipc STATIC ${MSIME_SERVER_IPC_SOURCES})
target_link_libraries(msime_server_ipc PUBLIC msime_server_core)
target_compile_options(msime_server_ipc PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)

# 语音（voice.cmake）与窗口（window.cmake）在 ipc.cmake 之后才 include，目标是否存在要到 server 目录
# 处理完才知道：推迟到目录末尾再决定链接谁。
function(msime_server_ipc_link_late_targets)
    if(TARGET msime_voice)
        target_link_libraries(msime_server_ipc PUBLIC msime_voice)
    endif()
    target_link_libraries(msime_server_ipc PUBLIC msime_server_window)
endfunction()
cmake_language(DEFER CALL msime_server_ipc_link_late_targets)
