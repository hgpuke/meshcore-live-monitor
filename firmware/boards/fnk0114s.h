#pragma once
#define MESHMON_LCD_LEGACY 1
#define MESHMON_LCD_QSPI 0

namespace board {
inline constexpr char model[] = "FNK0114S", target[] = "esp32";
inline constexpr unsigned flash_mib = 4, psram_mib = 0;
inline constexpr bool flash_storage = false;
inline constexpr unsigned node_partition_bytes = 320 * 1024;
inline constexpr auto lcd_host = SPI2_HOST, sd_host = SPI3_HOST;
inline constexpr int lcd_clock = 14, lcd_cs = 15, lcd_dc = 2, lcd_reset = -1;
inline constexpr int lcd_d0 = 13, lcd_d1 = 12, lcd_d2 = -1, lcd_d3 = -1;
inline constexpr int lcd_hz = 40'000'000, lcd_bl = 27, backlight_on = 1;
inline constexpr uint8_t lcd_madctl = 0x28;
inline constexpr int draw_rows = 16, fallback_rows = draw_rows;
inline constexpr int touch_cs = 33, touch_hz = 2'500'000;
inline constexpr char touch_calibration[] = "/sdcard/touch.cal";
inline constexpr int sd_clock = 18, sd_mosi = 23, sd_miso = 19, sd_cs = 5, sd_khz = 4'000;
}
