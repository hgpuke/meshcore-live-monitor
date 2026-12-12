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
    std::string name;
};

struct MapData {
    uint32_t west = 0, north = 0;
    uint16_t width = 0, height = 0;
    std::array<std::vector<std::array<MapPoint, 3>>, 3> fill;
    std::array<std::vector<std::array<MapPoint, 2>>, 2> roads;
    std::vector<Place> places;
    struct Size {
        size_t point_refs = 0, places = 0;
        std::array<size_t, 5> shapes{};
        std::array<uint32_t, 4> bounds{};
    };
    static bool validate(std::istream& stream, Size& size, const MapWindow* window = nullptr);
    bool load(std::istream& stream);
    bool load_window(std::istream& stream, const MapWindow& window, const Size& size);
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

} // namespace meshmon
