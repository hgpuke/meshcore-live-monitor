#pragma once

#include "registry.hpp"

#include <array>
#include <iosfwd>
#include <vector>

namespace meshmon {

struct Point {
    double x, y;
};

struct MapWindow {
    Point nw, se;
    bool contains(const MapWindow& view) const {
        return nw.x <= view.nw.x && nw.y <= view.nw.y && se.x >= view.se.x && se.y >= view.se.y;
    }
};

struct MapPoint {
    uint16_t x, y;
};

struct Place {
    MapPoint point;
    uint8_t tier;
    bool urban = false;
    std::string name;
};

struct MapData {
    uint32_t west = 0, north = 0;
    uint16_t width = 0, height = 0;
    std::array<std::vector<std::array<MapPoint, 3>>, 3> fill;
    std::array<std::vector<std::array<MapPoint, 2>>, 2> roads;
    std::vector<Place> places;
    std::streamoff places_offset = 0;
    uint16_t place_count = 0;
    std::streamoff urban_offset = 0;
    struct Size {
        size_t point_refs = 0, places = 0;
        size_t long_place_names = 0;
        std::array<size_t, 5> shapes{};
        std::array<uint32_t, 4> bounds{};
        std::streamoff urban_offset = 0;
    };
    enum class Invalid { data, format };
    static bool validate(std::istream& stream, Size& size, const MapWindow* window = nullptr,
                         Invalid* failure = nullptr);
    bool load(std::istream& stream);
    bool load_window(std::istream& stream, const MapWindow& window, const Size& size);
    bool load_places(std::istream& stream);
};

Point web_mercator(Position position);

class Viewport {
public:
    static constexpr int width = 480;
#ifdef ESP_PLATFORM
    static constexpr int height = 320;
#else
    static constexpr int height = 288;
#endif
    static constexpr double zoom_step = 1.5, min_scale = 0.046, max_scale = 0.96;
    Viewport() { reset(); }
    void reset();
    Point center() const { return center_; }
    bool restore(Point center, double scale);
    void zoom(double factor, Point screen);
    void pan(double dx, double dy);
    Point screen(Point world) const;
    Point world(Point screen) const;
    double scale() const { return scale_; }

private:
    Point center_{};
    double scale_ = 1;
};

// Screen-space runs for the optional, viewport-filtered SCB layer.
class UrbanMap {
public:
    struct Pixel { int16_t x, y; };
    struct Offset { int32_t x, y; };
    static constexpr int radius = 2, margin = 20;
    static constexpr size_t max_areas = 100;
    class Run {
    public:
        Run(int y, int left, int right)
            : packed_((uint32_t(y + margin) << 20) | (uint32_t(left + margin) << 10) | uint32_t(right + margin)) {}
        int y() const { return int(packed_ >> 20) - margin; }
        int left() const { return int((packed_ >> 10) & 1023) - margin; }
        int right() const { return int(packed_ & 1023) - margin; }
        bool operator<(Run other) const { return packed_ < other.packed_; }
    private:
        uint32_t packed_;
    };

    bool project(const char* path, const MapData& map, const Viewport& view, size_t max_runs,
                 const char** failure = nullptr);
    bool covers(const Viewport& view) const;
    void release();
    Offset offset() const { return offset_; }
    const std::vector<Run>& runs() const { return runs_; }
    size_t source_count() const { return source_count_; }
    size_t polygon_count() const { return polygon_count_; }
    size_t polygon_end(size_t i) const { return polygon_ends_[i]; }
    const Pixel* dots() const { return dots_.data(); }
    size_t dot_count() const { return dot_count_; }
    bool reduced() const { return reduced_; }

private:
    bool add_run(size_t first, size_t& max_runs, int y, int left, int right);
    MapWindow window_{};
    Point center_{};
    double scale_ = 0;
    std::string path_;
    Offset offset_{};
    std::vector<Run> runs_;
    std::array<uint16_t, max_areas> polygon_ends_{};
    std::array<Pixel, max_areas> dots_{};
    size_t source_count_ = 0, polygon_count_ = 0, dot_count_ = 0;
    bool reduced_ = false;
};

} // namespace meshmon
