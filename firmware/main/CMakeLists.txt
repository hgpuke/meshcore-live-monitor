idf_component_register(
    SRCS "main.cpp" "../../src/core/map.cpp" "../../src/presentation/base_map.cpp"
    INCLUDE_DIRS "../../src"
    PRIV_REQUIRES lvgl esp_lcd esp_driver_gpio esp_driver_spi esp_driver_sdspi fatfs esp_psram esp_timer
)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_17)
