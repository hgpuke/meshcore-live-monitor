find_package(Threads REQUIRED)
find_package(Freetype REQUIRED)
find_library(SDL2_LIBRARY NAMES SDL2 SDL2-2.0 libSDL2-2.0.so.0 REQUIRED)
find_library(MOSQUITTO_LIBRARY NAMES mosquitto libmosquitto.so.1 REQUIRED)

set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE FILEPATH "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)

if(NOT MESHMON_LVGL_SOURCE AND EXISTS "${PROJECT_SOURCE_DIR}/deps/lvgl/lvgl.h")
    set(MESHMON_LVGL_SOURCE "${PROJECT_SOURCE_DIR}/deps/lvgl")
endif()
if(MESHMON_LVGL_SOURCE)
    add_subdirectory("${MESHMON_LVGL_SOURCE}" "${PROJECT_BINARY_DIR}/lvgl" EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(lvgl URL https://github.com/lvgl/lvgl/archive/refs/tags/v9.5.0.tar.gz)
    FetchContent_MakeAvailable(lvgl)
endif()
target_link_libraries(lvgl PRIVATE Freetype::Freetype)

add_executable(meshcore-monitor main.cpp sources.cpp scene.cpp ../presentation/base_map.cpp ../presentation/traffic_graphics.cpp)
target_link_libraries(meshcore-monitor PRIVATE meshmon_core meshmon_crypto lvgl::lvgl
    Threads::Threads "${SDL2_LIBRARY}" "${MOSQUITTO_LIBRARY}")
target_compile_options(meshcore-monitor PRIVATE -Wall -Wextra -Wpedantic)
target_include_directories(meshcore-monitor SYSTEM PRIVATE "${MESHMON_JSON_INCLUDE}")
set_target_properties(meshcore-monitor PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

if(BUILD_TESTING)
    find_program(MESHMON_PYTHON NAMES python3 HINTS /usr/bin /usr/local/bin REQUIRED)
    add_test(NAME map_build COMMAND "${MESHMON_PYTHON}" "${PROJECT_SOURCE_DIR}/tools/make_map.py"
        --output "${PROJECT_BINARY_DIR}/lpi-test.lpm")
    set_tests_properties(map_build PROPERTIES FIXTURES_SETUP lpi_map)
    add_test(NAME capture_replay COMMAND meshcore-monitor --speed 0 --no-cache --run-for 3
        --map "${PROJECT_BINARY_DIR}/lpi-test.lpm")
    set_tests_properties(capture_replay PROPERTIES
        FIXTURES_REQUIRED lpi_map WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        ENVIRONMENT "SDL_VIDEODRIVER=dummy"
        PASS_REGULAR_EXPRESSION "positioned=74 reports=127 events=26 links=[1-9][0-9]+.*rejected=0 hash_mismatches=0 dropped=0"
        TIMEOUT 20)
    add_executable(trace_replay "${PROJECT_SOURCE_DIR}/tests/trace_replay.cpp" scene.cpp sources.cpp ../presentation/base_map.cpp ../presentation/traffic_graphics.cpp)
    target_include_directories(trace_replay SYSTEM PRIVATE "${MESHMON_JSON_INCLUDE}")
    target_link_libraries(trace_replay PRIVATE meshmon_core meshmon_crypto lvgl::lvgl
        Threads::Threads "${MOSQUITTO_LIBRARY}")
    add_test(NAME trace_replay COMMAND trace_replay "${PROJECT_BINARY_DIR}/lpi-test.lpm"
        "${PROJECT_SOURCE_DIR}/captures/lpi-10min.jsonl" "${PROJECT_SOURCE_DIR}/captures/meshat-corescope-lpi.json")
    set_tests_properties(trace_replay PROPERTIES FIXTURES_REQUIRED lpi_map TIMEOUT 20)
endif()
