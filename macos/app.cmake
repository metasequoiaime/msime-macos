# 输入法 app bundle 与输入源工具（include 自 macos/CMakeLists.txt）。

add_library(msime_imk STATIC
    ${MSIME_MACOS_DIR}/src/imk/ime_session.cpp
    ${MSIME_MACOS_DIR}/src/imk/key_translation.cpp
    ${MSIME_MACOS_DIR}/src/imk/menu_actions.cpp
    ${MSIME_MACOS_DIR}/src/imk/imk_text_client.mm
    ${MSIME_MACOS_DIR}/src/imk/input_controller.mm
)
target_link_libraries(msime_imk PUBLIC msime_tip_core "-framework InputMethodKit" "-framework AppKit"
    "-framework Carbon" "-framework ApplicationServices")
target_compile_options(msime_imk PRIVATE -Wno-nonportable-include-path $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)

set(MSIME_APP_INFO_PLIST ${CMAKE_CURRENT_BINARY_DIR}/Info.plist)
configure_file(${MSIME_MACOS_DIR}/Info.plist.in ${MSIME_APP_INFO_PLIST} @ONLY)

find_program(MSIME_XCRUN xcrun PATHS /usr/bin REQUIRED)
set(MSIME_SWIFT_BACKEND_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/MSIMEBackend.dylib")
add_custom_command(OUTPUT "${MSIME_SWIFT_BACKEND_OUTPUT}"
    COMMAND "${MSIME_XCRUN}" swiftc -parse-as-library -emit-library -module-name MSIMEBackend
        -target "arm64-apple-macosx${CMAKE_OSX_DEPLOYMENT_TARGET}"
        -Xlinker -install_name -Xlinker @rpath/MSIMEBackend.dylib
        -o "${MSIME_SWIFT_BACKEND_OUTPUT}"
        "${MSIME_MACOS_DIR}/../server/src/voice-input/mac/BackendSpeechAnalyzer.swift"
        -framework AVFoundation -framework Speech
    DEPENDS "${MSIME_MACOS_DIR}/../server/src/voice-input/mac/BackendSpeechAnalyzer.swift"
    COMMENT "Building SpeechAnalyzer Swift backend"
    VERBATIM)
add_custom_target(macos-swift-backend DEPENDS "${MSIME_SWIFT_BACKEND_OUTPUT}")

add_executable(MetasequoiaIME MACOSX_BUNDLE
    ${MSIME_MACOS_DIR}/src/app/main.mm
    ${MSIME_MACOS_DIR}/src/app/app_data.cpp
)
set_target_properties(MetasequoiaIME PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST ${MSIME_APP_INFO_PLIST}
    OUTPUT_NAME msime-macos
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/app)
target_link_libraries(MetasequoiaIME PRIVATE msime_imk)
if(TARGET msime_voice)
    target_link_libraries(MetasequoiaIME PRIVATE msime_voice)
endif()
add_dependencies(MetasequoiaIME macos-swift-backend)
target_link_libraries(MetasequoiaIME PRIVATE "${MSIME_SWIFT_BACKEND_OUTPUT}")
target_link_options(MetasequoiaIME PRIVATE -Wl,-rpath,@executable_path/../Frameworks)
# -ObjC：控制器类只经 Info.plist 按名字查找，静态库里的类必须强制链接进来。
target_link_options(MetasequoiaIME PRIVATE -ObjC)
target_compile_options(MetasequoiaIME PRIVATE -Wno-nonportable-include-path $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
if(TARGET msime_server_runtime_assets)
    add_dependencies(MetasequoiaIME msime_server_runtime_assets)
endif()

# Contents/Resources：随包数据（app_data → 启动时装进数据目录）、皮肤、音效、OpenCC、cpp-pinyin、图标。
# 设置应用随输入法一起分发。设置程序单独更新时也要重新打包。
add_dependencies(MetasequoiaIME MetasequoiaImeSettings)
set_property(TARGET MetasequoiaIME APPEND PROPERTY LINK_DEPENDS
    "$<TARGET_FILE:MetasequoiaImeSettings>"
    "${MSIME_MACOS_DIR}/tools/make_icons.sh"
    "${MSIME_MACOS_DIR}/tools/menu_icons.mm"
    "${MSIME_MACOS_DIR}/resources/en.lproj/InfoPlist.strings"
    "${MSIME_MACOS_DIR}/resources/zh_CN.lproj/InfoPlist.strings"
    "${MSIME_MACOS_DIR}/resources/zh-Hans.lproj/InfoPlist.strings"
    "${MSIME_REPO_ROOT}/server/src/settings/mac/Info.plist.in"
    "${MSIME_REPO_ROOT}/server/src/settings/mac/resources/en.lproj/InfoPlist.strings"
    "${MSIME_REPO_ROOT}/server/src/settings/mac/resources/zh_CN.lproj/InfoPlist.strings"
    "${MSIME_REPO_ROOT}/server/src/settings/mac/resources/zh-Hans.lproj/InfoPlist.strings"
    "${MSIME_APP_INFO_PLIST}"
    "${MSIME_REPO_ROOT}/resources/default_config/config.default.toml"
    "${MSIME_REPO_ROOT}/engine/radical/decomposition.txt")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(MSIME_VOICE_RUNTIME_DIR "${CMAKE_BINARY_DIR}/voice-runtime" CACHE PATH "Where fetch_voice_runtime.py puts the macOS sherpa-onnx runtime")
set(MSIME_VOICE_RUNTIME_LIBRARY "${MSIME_VOICE_RUNTIME_DIR}/libsherpa-onnx-c-api.dylib")
set(MSIME_VOICE_RUNTIME_STAMP "${CMAKE_CURRENT_BINARY_DIR}/voice-runtime.stamp")
add_custom_command(OUTPUT "${MSIME_VOICE_RUNTIME_STAMP}"
    COMMAND "${Python3_EXECUTABLE}" "${MSIME_REPO_ROOT}/scripts/fetch_voice_runtime.py" --platform macos --out "${MSIME_VOICE_RUNTIME_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${MSIME_VOICE_RUNTIME_STAMP}"
    DEPENDS "${MSIME_REPO_ROOT}/resources/voice-runtime.lock.json" "${MSIME_REPO_ROOT}/scripts/fetch_voice_runtime.py"
    COMMENT "Fetching the pinned sherpa-onnx runtime for on-device speech recognition"
    VERBATIM)
add_custom_target(macos-voice-runtime DEPENDS "${MSIME_VOICE_RUNTIME_STAMP}")
if(TARGET msime_voice)
    add_dependencies(MetasequoiaIME msime-voice-local macos-voice-runtime)
endif()

set(_helpers $<TARGET_BUNDLE_CONTENT_DIR:MetasequoiaIME>/Helpers)
set(_res $<TARGET_BUNDLE_CONTENT_DIR:MetasequoiaIME>/Resources)
set(_icons ${CMAKE_CURRENT_BINARY_DIR}/icons)
add_custom_command(TARGET MetasequoiaIME POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_res}/app_data/radical ${_res}/app_data/assets ${_res}/assets/opencc
        ${_res}/skins ${_icons}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${_helpers}
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${_helpers}/MetasequoiaImeSettings.app ${_helpers}/水杉输入法.app
    COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_BUNDLE_DIR:MetasequoiaImeSettings> ${_helpers}/水杉输入法.app
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_REPO_ROOT}/ui/assets/dict.txt ${_res}/assets
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_REPO_ROOT}/server/assets/tables/pinyin.txt
        ${MSIME_REPO_ROOT}/server/assets/tables/helpcode.txt
        ${MSIME_REPO_ROOT}/engine/googlepinyinime-rev/data/dict_pinyin.dat
        ${MSIME_REPO_ROOT}/resources/default_config/config.default.toml ${_res}/app_data
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_REPO_ROOT}/engine/radical/decomposition.txt
        ${_res}/app_data/radical
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_REPO_ROOT}/engine/helpcode/helpcodes ${_res}/app_data/helpcodes
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_REPO_ROOT}/server/assets/settings
        ${_res}/app_data/assets/settings
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_REPO_ROOT}/server/assets/audios ${_res}/assets/audios
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_REPO_ROOT}/skins ${_res}/skins
    # The source tree keeps these examples for development only.
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${_res}/skins/anime-demo ${_res}/skins/niya-demo ${_res}/skins/tokisaki
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_OPENCC_RUNTIME_FILES} ${_res}/assets/opencc
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_CPP_PINYIN_DICT_DIR} ${_res}/dict
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_MACOS_DIR}/resources ${_res}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_REPO_ROOT}/resources/local-asr-models.json ${_res}/local-asr-models.json
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${MSIME_REPO_ROOT}/resources/voice-models ${_res}/voice-models
    COMMAND sh ${MSIME_MACOS_DIR}/tools/make_icons.sh ${MSIME_REPO_ROOT}/server/assets/settings/msime.png ${_res} ${_icons}
    COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_CONTENT_DIR:MetasequoiaIME>/Frameworks
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:msime-voice-local> $<TARGET_BUNDLE_CONTENT_DIR:MetasequoiaIME>/MacOS/msime-voice-local
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MSIME_VOICE_RUNTIME_LIBRARY} $<TARGET_BUNDLE_CONTENT_DIR:MetasequoiaIME>/Frameworks/libsherpa-onnx-c-api.dylib
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MSIME_SWIFT_BACKEND_OUTPUT}" $<TARGET_BUNDLE_CONTENT_DIR:MetasequoiaIME>/Frameworks/MSIMEBackend.dylib
    VERBATIM)

add_executable(msime-input-source ${MSIME_MACOS_DIR}/src/app/input_source_tool.mm)
target_link_libraries(msime-input-source PRIVATE msime_platform "-framework Carbon" "-framework Foundation")
target_compile_options(msime-input-source PRIVATE -fobjc-arc)
set_target_properties(msime-input-source PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/app)
