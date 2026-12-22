#pragma once
#define MESHMON_LCD_LEGACY 0
#define MESHMON_LCD_QSPI 0
#define MESHMON_TOUCH_TDDI 0
#include "s3.h"

namespace board {
inline constexpr char model[] = "FNK0104S";
inline constexpr int lcd_clock = 12, lcd_cs = 10, lcd_dc = 46, lcd_reset = -1;
inline constexpr int lcd_d0 = 11, lcd_d1 = -1, lcd_d2 = -1, lcd_d3 = -1;
inline constexpr int lcd_hz = 40'000'000, lcd_bl = 45, backlight_on = 1;
inline constexpr int draw_rows = 24;
inline constexpr bool draw_in_psram = false;
inline constexpr bool lcd_swap_xy = true, lcd_mirror_x = false, lcd_mirror_y = false;
inline constexpr bool lcd_inverted = true;
inline constexpr int touch_sda = 16, touch_scl = 15, touch_reset = 18, touch_irq = 17;
inline constexpr int touch_address = 0x38, touch_hz = 100'000;
inline constexpr bool touch_swap = true, touch_mirror_x = false, touch_mirror_y = true;
}
