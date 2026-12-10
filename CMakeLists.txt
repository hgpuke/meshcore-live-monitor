cmake_minimum_required(VERSION 3.18)
project(meshcore_live_monitor LANGUAGES C CXX)

include(CTest)
include(FetchContent)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(MESHMON_GUI "Build the Linux LVGL/SDL emulator" ON)
set(MESHMON_JSON_INCLUDE "" CACHE PATH "Directory containing nlohmann/json.hpp")
set(MESHMON_LVGL_SOURCE "" CACHE PATH "Path to an existing LVGL 9.5 source tree")

if(NOT MESHMON_JSON_INCLUDE)
    find_package(nlohmann_json 3.11 QUIET)
    if(NOT TARGET nlohmann_json::nlohmann_json)
        FetchContent_Declare(nlohmann_json
            URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
            URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757f3)
        FetchContent_MakeAvailable(nlohmann_json)
    endif()
endif()

add_library(meshmon_core src/core/registry.cpp src/core/packet.cpp src/core/traffic.cpp src/core/map.cpp)
target_include_directories(meshmon_core PUBLIC src)
if(MESHMON_JSON_INCLUDE)
    target_include_directories(meshmon_core SYSTEM PRIVATE "${MESHMON_JSON_INCLUDE}")
else()
    target_link_libraries(meshmon_core PRIVATE nlohmann_json::nlohmann_json)
endif()
target_compile_options(meshmon_core PRIVATE -Wall -Wextra -Wpedantic)

find_package(OpenSSL REQUIRED COMPONENTS Crypto)
add_library(meshmon_crypto src/linux/crypto.cpp)
target_include_directories(meshmon_crypto PRIVATE src)
target_link_libraries(meshmon_crypto PRIVATE OpenSSL::Crypto)

if(BUILD_TESTING)
    add_executable(core_tests tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE meshmon_core meshmon_crypto)
    add_test(NAME core COMMAND core_tests "${CMAKE_CURRENT_SOURCE_DIR}/captures")
endif()

if(MESHMON_GUI)
    add_subdirectory(src/linux)
endif()
