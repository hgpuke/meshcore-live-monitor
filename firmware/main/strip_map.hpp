#pragma once

#include "presentation/base_map.hpp"

class StripMap {
public:
    bool load(meshmon::MapData& map, bool detail = false, size_t* heap_needed = nullptr);
    bool load_region(std::istream& file, const char* path, const meshmon::MapData::Size& size, meshmon::MapData& map);
    void project(const meshmon::Viewport& view);
    void draw(lv_layer_t* layer, const meshmon::BaseMapPalette& palette, const meshmon::UrbanMap& urban) const;

private:
    struct Pixel { int16_t x, y; };
    struct Vertex {
        meshmon::MapPoint source;
        Pixel screen;
    };
    void fill_strip(lv_layer_t* layer, const lv_area_t& clip, const meshmon::BaseMapPalette& palette,
                    const meshmon::UrbanMap& urban) const;

    uint32_t west_ = 0, north_ = 0;
    uint16_t width_ = 0, height_ = 0;
    int32_t offset_x_ = 0, offset_y_ = 0;
    bool minor_roads_ = false, detail_ = false;
    std::vector<Vertex> vertices_;
    std::array<std::vector<std::array<uint16_t, 3>>, 3> fill_;
    std::array<std::vector<std::array<uint16_t, 2>>, 2> roads_;
};
