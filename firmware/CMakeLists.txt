cmake_minimum_required(VERSION 3.22)

set(IDF_TARGET esp32 CACHE STRING "Freenove FNK0114S target")
set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig" CACHE FILEPATH "Generated ESP-IDF configuration")
set(MESHMON_LVGL_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../deps/lvgl" CACHE PATH "LVGL 9.5 source tree")
if(NOT EXISTS "${MESHMON_LVGL_SOURCE}/lvgl.h")
    include(FetchContent)
    FetchContent_Declare(lvgl
        URL https://github.com/lvgl/lvgl/archive/refs/tags/v9.5.0.tar.gz
        SOURCE_DIR "${CMAKE_BINARY_DIR}/deps/lvgl"
        SOURCE_SUBDIR _idf_component)
    FetchContent_MakeAvailable(lvgl)
    set(MESHMON_LVGL_SOURCE "${lvgl_SOURCE_DIR}")
endif()
list(APPEND EXTRA_COMPONENT_DIRS "${MESHMON_LVGL_SOURCE}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(meshcore-fnk0114s)

idf_component_get_property(lvgl_target lvgl COMPONENT_LIB)
target_include_directories(${lvgl_target} PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
