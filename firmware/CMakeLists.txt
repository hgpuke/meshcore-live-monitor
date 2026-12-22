cmake_minimum_required(VERSION 3.22)

set(MESHMON_BOARD FNK0114S CACHE STRING "Display board profile")
set_property(CACHE MESHMON_BOARD PROPERTY STRINGS FNK0114S FNK0104N FNK0104S)
string(TOLOWER "${MESHMON_BOARD}" board_name)
if(NOT MESHMON_BOARD MATCHES "^[a-zA-Z0-9_]+$" OR
   NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/boards/${board_name}.cmake")
    message(FATAL_ERROR "Unknown MESHMON_BOARD: ${MESHMON_BOARD}")
endif()
if(DEFINED MESHMON_CONFIGURED_BOARD AND NOT MESHMON_BOARD STREQUAL MESHMON_CONFIGURED_BOARD)
    message(FATAL_ERROR "Use a separate build directory for ${MESHMON_BOARD}")
endif()
set(MESHMON_CONFIGURED_BOARD "${MESHMON_BOARD}" CACHE INTERNAL "Board configured in this build directory")
include("${CMAKE_CURRENT_LIST_DIR}/boards/${board_name}.cmake")
if((DEFINED IDF_TARGET AND NOT IDF_TARGET STREQUAL board_target) OR
   (DEFINED ENV{IDF_TARGET} AND NOT "$ENV{IDF_TARGET}" STREQUAL board_target))
    message(FATAL_ERROR "${MESHMON_BOARD} requires IDF_TARGET=${board_target}")
endif()
set(IDF_TARGET "${board_target}" CACHE STRING "ESP-IDF target for the selected board")
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults;${CMAKE_CURRENT_LIST_DIR}/boards/${board_target}.defaults")
option(MESHMON_DISABLE_PSRAM "Build the board profile without PSRAM for fallback testing" OFF)
if(DEFINED MESHMON_CONFIGURED_PSRAM AND NOT MESHMON_DISABLE_PSRAM STREQUAL MESHMON_CONFIGURED_PSRAM)
    message(FATAL_ERROR "Use a separate build directory when changing MESHMON_DISABLE_PSRAM")
endif()
set(MESHMON_CONFIGURED_PSRAM "${MESHMON_DISABLE_PSRAM}" CACHE INTERNAL "PSRAM test option for this build directory")
if(MESHMON_DISABLE_PSRAM)
    list(APPEND SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/boards/no-psram.defaults")
endif()
set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig" CACHE FILEPATH "Generated ESP-IDF configuration")
set(MESHMON_LVGL_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../deps/lvgl" CACHE PATH "LVGL 9.5 source tree")
if(NOT EXISTS "${MESHMON_LVGL_SOURCE}/lvgl.h")
    include(FetchContent)
    FetchContent_Declare(lvgl
        URL https://github.com/lvgl/lvgl/archive/refs/tags/v9.5.0.tar.gz
        URL_HASH SHA256=34a955cdf3a2d005507b704e87357af669a114523b6d3f77b5344fdc68717bc6
        SOURCE_DIR "${CMAKE_BINARY_DIR}/deps/lvgl"
        SOURCE_SUBDIR _idf_component
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(lvgl)
    file(REMOVE "${lvgl_SOURCE_DIR}/Kconfig")
    set(MESHMON_LVGL_SOURCE "${lvgl_SOURCE_DIR}")
endif()
list(APPEND EXTRA_COMPONENT_DIRS "${MESHMON_LVGL_SOURCE}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
if(board_target STREQUAL "esp32s3")
    idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_CURRENT_LIST_DIR}/dependencies.esp32s3.lock")
endif()
project(meshcore-${board_name})

idf_component_get_property(lvgl_target lvgl COMPONENT_LIB)
target_include_directories(${lvgl_target} PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
