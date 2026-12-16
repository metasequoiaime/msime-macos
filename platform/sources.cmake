# platform/mac 的追加源文件（由 platform/CMakeLists.txt include）。负责人：server-core。
list(APPEND MSIME_PLATFORM_SOURCES
    mac/app_paths.cpp
    mac/aux_channel.mm
    mac/crypto.cpp
    mac/file_dialog.mm
    mac/fonts.mm
    mac/input_source.mm
    mac/keychain.mm
    mac/named_lock.cpp
    mac/pasteboard.mm
    mac/spelling.mm
    mac/system_settings.mm
    mac/win_sys.cpp
    mac/workspace.mm
)
# 上面这些用到的系统框架。msime_platform 在 include 本文件之后才创建，所以这里只记下名字，
# 由下面的 cmake_language(DEFER) 在目录处理完时挂上。
set(MSIME_PLATFORM_EXTRA_FRAMEWORKS
    "-framework CoreFoundation"
    "-framework CFNetwork"
    "-framework Security"
    "-framework Carbon"
    "-framework CoreGraphics"
    "-framework CoreText"
    "-framework UniformTypeIdentifiers"
)
cmake_language(DEFER CALL target_link_libraries msime_platform PUBLIC ${MSIME_PLATFORM_EXTRA_FRAMEWORKS})
