#pragma once
#define MESHMON_LCD_LEGACY 0
#define MESHMON_LCD_QSPI 1
#define MESHMON_TOUCH_TDDI 1
#include "s3.h"

namespace board {
inline constexpr char model[] = "FNK0104N";
inline constexpr int lcd_clock = 12, lcd_cs = 10, lcd_dc = -1, lcd_reset = -1;
inline constexpr int lcd_d0 = 11, lcd_d1 = 13, lcd_d2 = 14, lcd_d3 = 9;
inline constexpr int lcd_hz = 40'000'000, lcd_bl = 41, backlight_on = 1;
inline constexpr int draw_rows = 32;
inline constexpr bool draw_in_psram = true;
inline constexpr int native_width = 320, native_height = 480, column_alignment = 4;
inline constexpr int touch_sda = 38, touch_scl = 39, touch_reset = 48, touch_irq = 47;
inline constexpr int touch_address = 0x55, touch_hz = 100'000;
inline constexpr bool touch_swap = true, touch_mirror_x = false, touch_mirror_y = true;
}
