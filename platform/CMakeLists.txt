# Win32 头替身：INTERFACE 目标，只给本仓移植过来的代码用（engine/vendor 不链接它）。
add_library(msime_winshim INTERFACE)
target_include_directories(msime_winshim BEFORE INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/winshim)
target_compile_definitions(msime_winshim INTERFACE NOMINMAX=1 UNICODE=1 _UNICODE=1)

# macOS 平台工具：C++ 接口、ObjC++ 实现。新增文件追加到这个列表。
set(MSIME_PLATFORM_SOURCES
    mac/main_thread.mm
    mac/screen_coords.mm
    mac/string_convert.cpp
)
include(${CMAKE_CURRENT_SOURCE_DIR}/sources.cmake OPTIONAL)

add_library(msime_platform STATIC ${MSIME_PLATFORM_SOURCES})
target_include_directories(msime_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/.. ${CMAKE_CURRENT_SOURCE_DIR}/mac)
target_compile_options(msime_platform PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
target_link_libraries(msime_platform PUBLIC "-framework Foundation" "-framework AppKit")
