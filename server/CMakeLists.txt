# Server 逻辑按模块分片维护（见 docs/PORTING.md「目录与归属」），这里只按依赖顺序 include。
set(MSIME_SERVER_DIR ${CMAKE_CURRENT_SOURCE_DIR})
foreach(part core ipc voice window panels settings tests)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/${part}.cmake OPTIONAL)
endforeach()
