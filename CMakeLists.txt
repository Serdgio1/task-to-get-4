cmake_minimum_required(VERSION 3.20)
project(log_searcher CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")

include(FetchContent)

FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG        v0.18.7
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(httplib)

FetchContent_Declare(json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)
set(JSON_BuildTests OFF CACHE INTERNAL "")
set(JSON_Install OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(json)

add_executable(log_searcher src/main.cpp)
target_include_directories(log_searcher PRIVATE src)
target_link_libraries(log_searcher PRIVATE
    httplib::httplib
    nlohmann_json::nlohmann_json
)
target_compile_definitions(log_searcher PRIVATE
    "STATIC_DIR_MACRO=\"${CMAKE_SOURCE_DIR}/static\""
)
if(APPLE)
    target_link_libraries(log_searcher PRIVATE "-framework CoreFoundation")
endif()

add_executable(generate_logs src/generate_logs.cpp)
target_include_directories(generate_logs PRIVATE src)

add_executable(bench_cli src/bench_cli.cpp)
target_include_directories(bench_cli PRIVATE src)
target_link_libraries(bench_cli PRIVATE nlohmann_json::nlohmann_json)
if(APPLE)
    target_link_libraries(bench_cli PRIVATE "-framework CoreFoundation")
endif()
