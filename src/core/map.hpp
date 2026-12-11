#pragma once

#include "registry.hpp"

#include <array>
#include <iosfwd>
#include <vector>

namespace meshmon {

struct Point {
    double x, y;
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
    struct Size { size_t point_refs, places; };
    static bool validate(std::istream& stream, Size& size);
    bool load(std::istream& stream);
};

Point web_mercator(Position position);

class Viewport {
public:
    static constexpr int width = 480, height = 288;
    static constexpr double zoom_step = 1.5, max_scale = 0.96;
    Viewport() { reset(); }
    void reset();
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
