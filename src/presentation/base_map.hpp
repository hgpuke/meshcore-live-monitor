#pragma once

#include "core/map.hpp"
#include <lvgl.h>

namespace meshmon {

struct BaseMapPalette {
    uint32_t land, urban, water, minor_road, major_road, park, rail, waterway, district;
};

inline constexpr BaseMapPalette light_base_map{0xb5c8a6, 0xfaf8ef, 0x9fc9e7, 0xc3cec6, 0xa9b8ad, 0x94ae88, 0x797781, 0x4f8eb8, 0x959b9e};
inline constexpr BaseMapPalette dark_base_map{0x202e27, 0x45534a, 0x0c1c2b, 0x344347, 0x485857, 0x304438, 0x85848f, 0x5290b0, 0x70797c};

struct NodePalette {
    uint32_t outline, relay, node;
};

inline constexpr NodePalette light_nodes{0x263e49, 0x70b69d, 0x9bbdd3};
inline constexpr NodePalette dark_nodes{0x0a1219, 0xb9eddd, 0x9eb5c5};

Point map_screen_point(const MapData& map, const Viewport& view, MapPoint point);
void draw_base_map(lv_layer_t* layer, const MapData& map, const Viewport& view, const BaseMapPalette& palette,
                   const UrbanMap& urban);

int draw_map_node(lv_layer_t* layer, Point point, Role role, const NodePalette& palette);

} // namespace meshmon
