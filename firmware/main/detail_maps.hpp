#pragma once

#include "strip_map.hpp"

class DetailMaps {
public:
    void read_manifest(bool flash_ready);
    void release();
    void select(const meshmon::Viewport& view, meshmon::MapData& region, meshmon::UrbanMap& urban);
    const meshmon::MapData* data() const { return active_ ? &map_ : nullptr; }
    const StripMap& raster() const { return strip_; }
    const char* path() const { return active_path_.c_str(); }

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
    meshmon::MapWindow extent_{};
    double active_scale_ = 0;
    std::string active_path_;
    char library_dir_[32]{};
    bool load_sheet(const char* path, const meshmon::MapWindow& bounds, const meshmon::Viewport& view,
                    meshmon::MapData& region, meshmon::UrbanMap& urban);
    bool active_ = false;
};
