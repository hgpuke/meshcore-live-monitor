#pragma once

#include "core/map.hpp"
#include <lvgl.h>

namespace meshmon {

struct BaseMapPalette {
    uint32_t land, water, minor_road, major_road;
};

inline constexpr BaseMapPalette light_base_map{0xe4e9e2, 0x9fc9e7, 0xc3cec6, 0xa9b8ad};
inline constexpr BaseMapPalette dark_base_map{0x253437, 0x0c1c2b, 0x344347, 0x485857};

Point map_screen_point(const MapData& map, const Viewport& view, MapPoint point);
void draw_base_map(lv_layer_t* layer, const MapData& map, const Viewport& view, const BaseMapPalette& palette);

} // namespace meshmon
