# Header-only dependencies are vendored under third_party/ so the bundle never links against
# a package manager's dylibs. Boost is only needed for its headers at build time.
find_package(Boost REQUIRED)
find_package(Threads REQUIRED)
find_package(SQLite3 REQUIRED)

add_library(fmt_header_only INTERFACE)
target_include_directories(fmt_header_only SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/third_party/fmt/include)
target_compile_definitions(fmt_header_only INTERFACE FMT_HEADER_ONLY=1)
add_library(fmt::fmt-header-only ALIAS fmt_header_only)
add_library(fmt::fmt ALIAS fmt_header_only)

add_library(spdlog_header_only INTERFACE)
target_include_directories(spdlog_header_only SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/third_party/spdlog/include)
target_compile_definitions(spdlog_header_only INTERFACE SPDLOG_FMT_EXTERNAL)
target_link_libraries(spdlog_header_only INTERFACE fmt_header_only)
add_library(spdlog::spdlog_header_only ALIAS spdlog_header_only)
add_library(spdlog::spdlog ALIAS spdlog_header_only)

add_library(tomlplusplus INTERFACE)
target_include_directories(tomlplusplus SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/third_party/tomlplusplus)
add_library(tomlplusplus::tomlplusplus ALIAS tomlplusplus)

add_library(nlohmann_json INTERFACE)
target_include_directories(nlohmann_json SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/third_party/nlohmann/include)
add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json)
