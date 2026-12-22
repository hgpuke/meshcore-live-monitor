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
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps/json_include/nlohmann/json.hpp")
        set(MESHMON_JSON_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/deps/json_include")
    else()
        set(MESHMON_JSON_INCLUDE "${CMAKE_BINARY_DIR}/deps/json_include")
        set(json_header "${MESHMON_JSON_INCLUDE}/nlohmann/json.hpp")
        file(MAKE_DIRECTORY "${MESHMON_JSON_INCLUDE}/nlohmann")
        file(DOWNLOAD
            https://raw.githubusercontent.com/nlohmann/json/v3.11.2/single_include/nlohmann/json.hpp
            "${json_header}"
            EXPECTED_HASH SHA256=665fa14b8af3837966949e8eb0052d583e2ac105d3438baba9951785512cf921
            TLS_VERIFY ON TIMEOUT 30)
    endif()
endif()

add_library(meshmon_core src/core/registry.cpp src/core/node_snapshot.cpp src/core/node_flash.cpp src/core/packet.cpp src/core/public_chat.cpp src/core/traffic.cpp src/core/map.cpp)
target_include_directories(meshmon_core PUBLIC src)
target_include_directories(meshmon_core SYSTEM PRIVATE "${MESHMON_JSON_INCLUDE}")
target_compile_options(meshmon_core PRIVATE -Wall -Wextra -Wpedantic)

find_package(OpenSSL REQUIRED COMPONENTS Crypto)
add_library(meshmon_crypto src/linux/crypto.cpp)
target_include_directories(meshmon_crypto PRIVATE src)
target_link_libraries(meshmon_crypto PRIVATE OpenSSL::Crypto)

if(BUILD_TESTING)
    add_executable(core_tests tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE meshmon_core meshmon_crypto)
    add_test(NAME core COMMAND core_tests "${CMAKE_CURRENT_SOURCE_DIR}/captures")
    add_executable(flash_map_image_tests tests/flash_map_image_tests.cpp)
    target_include_directories(flash_map_image_tests PRIVATE firmware/main)
    target_compile_options(flash_map_image_tests PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME flash-map-image COMMAND flash_map_image_tests)
    add_executable(history_log_tests tests/history_log_tests.cpp)
    target_include_directories(history_log_tests PRIVATE firmware/main)
    target_compile_options(history_log_tests PRIVATE -Wall -Wextra -Wpedantic)
    add_test(NAME history-log COMMAND history_log_tests)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME map-package COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/map_package_tests.py")
    endif()
endif()

if(MESHMON_GUI)
    add_subdirectory(src/linux)
endif()
