# msime_voice：server/src/voice-input 与 engine/voice 的 macOS 部分。负责人：voice（见 docs/PORTING.md）。
#
# 对应参考实现 server/CMakeLists.txt 里语音输入那部分源文件，以及它对 engine/voice 的
# MetasequoiaIme::Voice / MetasequoiaIme::VoiceCapture（miniaudio，CoreAudio 后端）的依赖。
# Windows 的 WinHTTP WebSocket / SendInput / 剪贴板 / WASAPI 会话静音 / UIA 焦点跟踪在
# voice-input/ 与 voice-input/mac/ 下按 macOS 重写，见 docs/porting-log.md 的「voice」一节。

set(MSIME_VOICE_SRC_DIR ${MSIME_SERVER_DIR}/src/voice-input)

# engine/voice 由 engine 的 METASEQUOIA_IME_BUILD_VOICE 选项控制；这里不依赖那个开关，
# 没加进来时自己加（引擎核心目标不会因此获得语音依赖）。
if(NOT TARGET MetasequoiaIme::Voice)
    add_subdirectory(${MSIME_ENGINE_DIR}/voice ${CMAKE_BINARY_DIR}/engine-voice)
endif()

find_package(CURL REQUIRED)
find_package(ZLIB REQUIRED)

# 波形提示条与结果卡片：参考实现的 D2D/DWrite 绘制代码经 scripts/apple-graphics-rename.py 改成 msimeui 的
# Quartz/CoreText 接口，窗口是 msimeui 的宿主窗口（非激活 NSPanel）。关掉时退回 mac/voice_overlay_fallback_mac.cpp
# （提示条不画，结果放剪贴板 + 通知）。
if(TARGET msimeui)
    set(_msime_voice_overlays_default ON)
else()
    set(_msime_voice_overlays_default OFF)
endif()
option(MSIME_VOICE_OVERLAYS "Draw the wave overlay / result card with msimeui (Quartz/CoreText)" ${_msime_voice_overlays_default})

set(MSIME_VOICE_SOURCES
    ${MSIME_VOICE_SRC_DIR}/cue_player.cpp
    ${MSIME_VOICE_SRC_DIR}/doubao_asr_client.cpp
    ${MSIME_VOICE_SRC_DIR}/system_audio_muter.cpp
    ${MSIME_VOICE_SRC_DIR}/voice_batch_protocol.cpp
    ${MSIME_VOICE_SRC_DIR}/voice_input_overlay_utils.cpp
    ${MSIME_VOICE_SRC_DIR}/voice_input_service.cpp
    ${MSIME_VOICE_SRC_DIR}/voice_providers.cpp
    ${MSIME_VOICE_SRC_DIR}/voice_target.cpp
    ${MSIME_VOICE_SRC_DIR}/local_asr_client.cpp
    ${MSIME_VOICE_SRC_DIR}/local/LocalAsr.cpp
    ${MSIME_VOICE_SRC_DIR}/mac/device_speech.mm
    ${MSIME_VOICE_SRC_DIR}/mac/voice_event_tap_mac.cpp
    ${MSIME_VOICE_SRC_DIR}/mac/voice_platform_mac.mm
    ${MSIME_VOICE_SRC_DIR}/mac/websocket_mac.mm
)
if(MSIME_VOICE_OVERLAYS)
    list(APPEND MSIME_VOICE_SOURCES
        ${MSIME_VOICE_SRC_DIR}/wave_overlay.cpp
        ${MSIME_VOICE_SRC_DIR}/voice_result_card.cpp
        ${MSIME_VOICE_SRC_DIR}/voice_result_preview.cpp)
else()
    # ui/compat 还没有 D2D/DWrite 时的替身：同一套 WaveOverlay / VoiceResultCard 接口，
    # 提示条不画；结果卡片的文字放进剪贴板并弹通知，保证识别结果不会丢。
    list(APPEND MSIME_VOICE_SOURCES ${MSIME_VOICE_SRC_DIR}/mac/voice_overlay_fallback_mac.cpp)
endif()

add_library(msime_voice STATIC ${MSIME_VOICE_SOURCES})
target_include_directories(msime_voice
    PUBLIC
        ${MSIME_SERVER_DIR}/src
        ${MSIME_REPO_ROOT}
        ${MSIME_ENGINE_DIR}
    PRIVATE
        # cue_player.cpp 直接用 miniaudio 的 ma_engine；实现体在 VoiceCapture 里。
        ${MSIME_ENGINE_DIR}/voice/third_party/miniaudio
        ${MSIME_ENGINE_DIR}/voice/third_party
        ${MSIME_VOICE_SRC_DIR}/local
        ${MSIME_REPO_ROOT}/platform/mac)
target_compile_features(msime_voice PUBLIC cxx_std_20)
target_compile_options(msime_voice PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
target_link_libraries(msime_voice
    PUBLIC
        MetasequoiaIme::Voice
        MetasequoiaIme::VoiceCapture
        msime_winshim
        msime_platform
        fmt::fmt-header-only
        tomlplusplus::tomlplusplus
        nlohmann_json::nlohmann_json
        CURL::libcurl
        ZLIB::ZLIB
        Threads::Threads
        "-framework Foundation"
        "-framework CFNetwork"
        "-framework AppKit"
        "-framework ApplicationServices"
        "-framework Carbon"
        "-framework CoreAudio"
        "-framework AudioToolbox"
        "-framework Speech"
        "-framework AVFoundation")
if(TARGET msime_server_common)
    target_link_libraries(msime_voice PUBLIC msime_server_common)
endif()
if(MSIME_VOICE_OVERLAYS AND TARGET msimeui)
    target_link_libraries(msime_voice PUBLIC msimeui)
endif()
# Local on-device recognition helper (sherpa-onnx runtime loaded at first use).
add_executable(msime-voice-local
    ${MSIME_VOICE_SRC_DIR}/local/LocalAsrHelper.cpp
    ${MSIME_VOICE_SRC_DIR}/local/LocalAsr.cpp)
target_include_directories(msime-voice-local PRIVATE
    ${MSIME_VOICE_SRC_DIR}/local
    ${MSIME_ENGINE_DIR}/voice/third_party
    ${MSIME_REPO_ROOT})
target_compile_features(msime-voice-local PRIVATE cxx_std_20)
target_link_libraries(msime-voice-local PRIVATE nlohmann_json::nlohmann_json Threads::Threads)
set_target_properties(msime-voice-local PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# The service calls config / ipc / log / utils from msime_server_core and msime_server_ipc;
# those libraries come last on the final app link line (macos/CMakeLists.txt).

# ---------------------------------------------------------------------------------------------------
# 测试：参考实现 server/tests 里与语音相关、能在 macOS 上跑的那部分。纯策略测试直接编参考实现的
# 测试源文件；要换掉 Windows 钩子 / 消息泵的，用 voice-input/tests/ 下的 macOS 版。
if(BUILD_TESTING)
    set(_voice_tests_dir ${MSIME_SERVER_DIR}/tests)
    set(_voice_mac_tests_dir ${MSIME_VOICE_SRC_DIR}/tests)

    function(msime_voice_test name)
        cmake_parse_arguments(ARG "" "" "SOURCES;LIBS;DEFS" ${ARGN})
        add_executable(${name} ${ARG_SOURCES})
        target_include_directories(${name} PRIVATE
            ${MSIME_SERVER_DIR}/src ${MSIME_SERVER_DIR} ${MSIME_REPO_ROOT} ${MSIME_ENGINE_DIR}
            ${MSIME_ENGINE_DIR}/voice/third_party ${MSIME_VOICE_SRC_DIR}/local
            ${MSIME_REPO_ROOT}/platform/mac
            # toml++/toml.h shim generated by core.cmake (config/ime_config.h includes it).
            ${CMAKE_BINARY_DIR}/generated)
        target_compile_features(${name} PRIVATE cxx_std_20)
        target_compile_definitions(${name} PRIVATE ${ARG_DEFS})
        target_link_libraries(${name} PRIVATE msime_winshim ${ARG_LIBS})
    endfunction()

    msime_voice_test(test_voice_target SOURCES ${_voice_tests_dir}/src/test_voice_target.cpp)
    add_test(NAME voice_target COMMAND test_voice_target)

    msime_voice_test(test_voice_commit_policy SOURCES ${_voice_tests_dir}/src/test_voice_commit_policy.cpp)
    add_test(NAME voice_commit_policy COMMAND test_voice_commit_policy)

    msime_voice_test(test_voice_result_card SOURCES ${_voice_tests_dir}/src/test_voice_result_card.cpp)
    add_test(NAME voice_result_card COMMAND test_voice_result_card)

    msime_voice_test(test_voice_overlay_layout SOURCES ${_voice_mac_tests_dir}/test_voice_overlay_layout_mac.cpp)
    add_test(NAME voice_overlay_layout COMMAND test_voice_overlay_layout)

    msime_voice_test(test_local_asr_client
        SOURCES ${_voice_mac_tests_dir}/test_local_asr_client.cpp
                ${MSIME_VOICE_SRC_DIR}/local_asr_client.cpp
                ${MSIME_VOICE_SRC_DIR}/local/LocalAsr.cpp
        DEFS "MSIME_VOICE_LOCAL_HELPER=\"${_voice_mac_tests_dir}/local_voice_helper_fixture.py\""
        LIBS nlohmann_json::nlohmann_json)
    add_test(NAME local_asr_client COMMAND test_local_asr_client)
    set_tests_properties(local_asr_client PROPERTIES ENVIRONMENT "MSIME_VOICE_LOCAL_HELPER=${_voice_mac_tests_dir}/local_voice_helper_fixture.py")

    # The registry-style cases the reference compiled into its big test executable.
    msime_voice_test(test_voice_protocols
        SOURCES
            ${_voice_mac_tests_dir}/voice_test_main.cpp
            ${_voice_tests_dir}/src/test_voice_composition_pipe.cpp
            ${_voice_tests_dir}/src/test_voice_providers.cpp
            ${_voice_tests_dir}/src/test_voice_batch_protocol.cpp
            ${MSIME_VOICE_SRC_DIR}/voice_batch_protocol.cpp
            ${MSIME_VOICE_SRC_DIR}/voice_providers.cpp
        LIBS MetasequoiaIme::Voice nlohmann_json::nlohmann_json tomlplusplus::tomlplusplus Boost::headers)
    add_test(NAME voice_protocols COMMAND test_voice_protocols)

    if(EXISTS ${MSIME_SERVER_DIR}/src/ipc/voice_control_dispatch.cpp)
        msime_voice_test(test_voice_control_dispatch
            SOURCES ${_voice_tests_dir}/src/test_voice_control_dispatch.cpp
                    ${MSIME_SERVER_DIR}/src/ipc/voice_control_dispatch.cpp)
        add_test(NAME voice_control_dispatch COMMAND test_voice_control_dispatch)
    endif()

    # Gesture translation (kVK_* / NSEvent flags -> VK) and the hook state machine entry.
    # Drives the real voice_input_service.cpp control queue and key entry with fakes for every
    # external effect (macOS port of server/tests/src/test_voice_lock_recovery.cpp).
    msime_voice_test(test_voice_lock_recovery
        SOURCES
            ${_voice_mac_tests_dir}/test_voice_lock_recovery_mac.cpp
            ${MSIME_VOICE_SRC_DIR}/voice_input_service.cpp
            ${MSIME_VOICE_SRC_DIR}/voice_providers.cpp
            ${MSIME_VOICE_SRC_DIR}/voice_batch_protocol.cpp
            ${MSIME_VOICE_SRC_DIR}/local_asr_client.cpp
            ${MSIME_VOICE_SRC_DIR}/local/LocalAsr.cpp
        DEFS MSIME_VOICE_CONTROL_TEST
        LIBS MetasequoiaIme::Voice msime_platform CURL::libcurl fmt::fmt-header-only nlohmann_json::nlohmann_json
             tomlplusplus::tomlplusplus Boost::headers)
    add_test(NAME voice_lock_recovery COMMAND test_voice_lock_recovery)
    set_tests_properties(voice_lock_recovery PROPERTIES TIMEOUT 120)

    # Production control / delivery bodies extracted from voice_input_service.cpp (reference
    # generator; its C++ body extractor lives in the mac tests directory because the reference
    # keeps it under windows/tests).
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(_voice_service_source ${MSIME_VOICE_SRC_DIR}/voice_input_service.cpp)
    set(_voice_service_generator ${_voice_tests_dir}/generate_voice_service_fixture.py)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        ${_voice_service_source} ${_voice_service_generator} ${_voice_mac_tests_dir}/generate_reconnect_fixture.py)
    execute_process(COMMAND ${Python3_EXECUTABLE} ${_voice_service_generator}
        ${_voice_service_source} ${_voice_mac_tests_dir} ${CMAKE_CURRENT_BINARY_DIR}/voice_service_source.h
        COMMAND_ERROR_IS_FATAL ANY)
    msime_voice_test(test_voice_service_lifecycle SOURCES ${_voice_tests_dir}/src/test_voice_service_lifecycle.cpp)
    target_include_directories(test_voice_service_lifecycle PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
    add_test(NAME voice_service_lifecycle COMMAND test_voice_service_lifecycle)
    set_tests_properties(voice_service_lifecycle PROPERTIES TIMEOUT 15)

    # Real NSURLSession WebSocket transport + the Doubao binary protocol against a loopback
    # fixture (no credentials, no network).
    msime_voice_test(test_voice_websocket_mac
        SOURCES ${_voice_mac_tests_dir}/test_websocket_mac.mm ${MSIME_VOICE_SRC_DIR}/mac/websocket_mac.mm
        LIBS "-framework Foundation" "-framework CFNetwork")
    target_compile_options(test_voice_websocket_mac PRIVATE -fobjc-arc)
    add_test(NAME voice_websocket_mac COMMAND test_voice_websocket_mac)
    set_tests_properties(voice_websocket_mac PROPERTIES TIMEOUT 30)

    # DoubaoAsrClient end to end: binary protocol + gzip over the NSURLSession transport.
    msime_voice_test(test_voice_doubao_loopback
        SOURCES ${_voice_mac_tests_dir}/test_doubao_asr_loopback.cpp ${MSIME_VOICE_SRC_DIR}/doubao_asr_client.cpp
                ${MSIME_VOICE_SRC_DIR}/voice_providers.cpp
                ${MSIME_VOICE_SRC_DIR}/mac/websocket_mac.mm
        LIBS nlohmann_json::nlohmann_json tomlplusplus::tomlplusplus Boost::headers ZLIB::ZLIB
             "-framework Foundation" "-framework CFNetwork")
    target_compile_options(test_voice_doubao_loopback PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    add_test(NAME voice_doubao_loopback COMMAND test_voice_doubao_loopback)
    set_tests_properties(voice_doubao_loopback PROPERTIES TIMEOUT 30)

    # CoreAudio muter round trip against a crash-state file (does not touch the real device
    # unless MSIME_VOICE_TEST_REAL_DEVICE=1).
    msime_voice_test(test_voice_system_audio_muter
        SOURCES ${_voice_mac_tests_dir}/test_system_audio_muter_mac.cpp ${MSIME_VOICE_SRC_DIR}/system_audio_muter.cpp
        LIBS "-framework CoreAudio" "-framework CoreFoundation")
    add_test(NAME voice_system_audio_muter COMMAND test_voice_system_audio_muter)
endif()
