set(board_sources display.cpp board_storage.cpp flash_maps.cpp)
set(board_dependencies "")
if(board_target STREQUAL "esp32s3")
    list(APPEND board_sources touch_capacitive.cpp)
    list(APPEND board_dependencies esp_driver_i2c esp_driver_sdmmc)
else()
    list(APPEND board_sources touch.cpp)
endif()
idf_component_register(
    SRCS "main.cpp" "live.cpp" "diagnostics.cpp" "view_settings.cpp" "node_refresh.cpp" "crypto.cpp" "traffic_view.cpp" "monitor_views.cpp" "history.cpp" ${board_sources} "strip_map.cpp" "detail_maps.cpp" "map_library.cpp" "map_text.c" "map_text_10.c" "map_text_14.c" "sd_maintenance.cpp" "../../src/core/map.cpp" "../../src/core/registry.cpp" "../../src/core/node_snapshot.cpp" "../../src/core/node_flash.cpp" "../../src/core/packet.cpp" "../../src/core/public_chat.cpp" "../../src/core/traffic.cpp" "../../src/presentation/base_map.cpp" "../../src/presentation/traffic_graphics.cpp"
    INCLUDE_DIRS "../../src" "../boards"
    PRIV_REQUIRES esp_partition vfs lvgl esp_lcd esp_driver_gpio esp_driver_spi esp_driver_sdspi fatfs esp_timer esp_wifi esp_netif esp_event nvs_flash mbedtls esp_http_server esp_http_client ${board_dependencies}
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    MESHMON_BOARD_HEADER="${board_name}.h")
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)

option(MESHMON_WIFI_DIAGNOSTICS "Build the Wi-Fi and MQTT diagnostic firmware" OFF)
if(MESHMON_WIFI_DIAGNOSTICS)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MESHMON_WIFI_DIAGNOSTICS)
    target_sources(${COMPONENT_LIB} PRIVATE "wifi_diagnostics.cpp" "network_probes.cpp")
endif()

set(json_include "${CMAKE_CURRENT_LIST_DIR}/../../deps/json_include")
if(NOT EXISTS "${json_include}/nlohmann/json.hpp")
    set(json_include "${CMAKE_BINARY_DIR}/deps/json_include")
    if(NOT EXISTS "${json_include}/nlohmann/json.hpp")
        file(MAKE_DIRECTORY "${json_include}/nlohmann")
        set(json_header "${json_include}/nlohmann/json.hpp")
        file(DOWNLOAD
            https://raw.githubusercontent.com/nlohmann/json/v3.11.2/single_include/nlohmann/json.hpp
            "${json_header}.part"
            EXPECTED_HASH SHA256=665fa14b8af3837966949e8eb0052d583e2ac105d3438baba9951785512cf921
            TLS_VERIFY ON TIMEOUT 30)
        file(RENAME "${json_header}.part" "${json_header}")
    endif()
endif()
target_include_directories(${COMPONENT_LIB} SYSTEM PRIVATE "${json_include}")
