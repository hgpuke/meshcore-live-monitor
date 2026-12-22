#pragma once

namespace board {
inline constexpr char target[] = "esp32s3";
inline constexpr unsigned flash_mib = 16, psram_mib = 8;
inline constexpr bool flash_storage = true;
inline constexpr unsigned node_partition_bytes = 512 * 1024;
inline constexpr auto lcd_host = SPI2_HOST;
inline constexpr int sd_clock = 5, sd_cmd = 4, sd_d0 = 6, sd_khz = 20'000;
inline constexpr int fallback_rows = 16;
}
