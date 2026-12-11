#pragma once

#include "strip_map.hpp"

class DetailMaps {
public:
    void read_manifest();
    void select(const meshmon::Viewport& view);
    const meshmon::MapData* data() const { return active_ ? &map_ : nullptr; }
    const StripMap& raster() const { return strip_; }

private:
    struct Entry {
        std::string file;
        double west, north, east, south;
        double min_scale, max_scale;
    };

    std::vector<Entry> entries_;
    meshmon::MapData map_;
    StripMap strip_;
    meshmon::MapWindow window_{};
    uint16_t eligible_ = 0;
    bool active_ = false;
};
