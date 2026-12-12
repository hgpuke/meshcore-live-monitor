#pragma once

#include "core/map.hpp"
#include "core/traffic.hpp"

#include <lvgl.h>

namespace meshmon::graphics {

inline constexpr int line_lifetime = 2700, plan_lifetime = 2100, flight_time = 610;
inline constexpr int64_t trace_lifetime_ms = 180'000;
inline constexpr int tile_width = 80, tile_height = 16;
inline constexpr int trace_tile_width = 40, trace_tile_height = 8;
inline constexpr size_t trace_scratch_bytes = LV_DRAW_BUF_STRIDE(trace_tile_width, LV_COLOR_FORMAT_ARGB8888) * trace_tile_height;
inline constexpr uint32_t light_packet = 0xe65c00, light_outline = 0xf1f7f5, light_planned = 0x4d6079;
inline constexpr uint32_t dark_packet = 0xff9500, dark_outline = 0x0a1219, dark_planned = 0xafc2d7;

bool line(lv_layer_t* layer, Point from, Point to, uint32_t color, int width = 1,
          uint8_t opa = 255, int dash = 0);
bool line_intersects(Point from, Point to, const lv_area_t& area, int margin);
bool trace_ring_bounds(Point from, Point to, lv_area_t& bounds);
lv_opa_t trace_opacity(int64_t age);
// Tiled mode blends synchronously. Finish earlier tasks on the target buffer first.
bool draw_trace(lv_layer_t* layer, Point from, Point to, uint32_t color, uint32_t outline,
                lv_opa_t opacity, bool verified, bool tiled = false);
void draw_active_link(lv_layer_t* layer, Point from, Point to, Evidence evidence, int64_t age,
                      uint32_t color, uint32_t outline, uint32_t planned);
Point pulse_position(Point from, Point to, int64_t age);

} // namespace meshmon::graphics
