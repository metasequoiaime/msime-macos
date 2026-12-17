cmake_minimum_required(VERSION 3.25)
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Apple Silicon only" FORCE)
# Darwin initializes the deployment target cache during project().
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET})
    set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS version" FORCE)
endif()
project(MetasequoiaImeMac VERSION 0.9.0 LANGUAGES C CXX OBJC OBJCXX)

if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

include(CTest)
include(cmake/ThirdParty.cmake)

set(MSIME_REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
set(MSIME_VENDOR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/vendor)
set(MSIME_ENGINE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/engine)

add_subdirectory(engine)
add_subdirectory(platform)

# 各模块按 docs/PORTING.md 的归属各自维护 CMake；尚未移植完的模块不存在时跳过。
foreach(component ui server macos)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${component}/CMakeLists.txt)
        add_subdirectory(${component})
    endif()
endforeach()
