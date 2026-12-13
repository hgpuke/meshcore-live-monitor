#include "base_map.hpp"

#include <algorithm>
#include <cmath>

namespace meshmon {
namespace {
template<size_t N>
bool intersects(const std::array<Point, N>& points, const lv_area_t& clip) {
    const auto outside = [&](auto test) { return std::all_of(points.begin(), points.end(), test); };
    // Allow pixels from the antialiased triangle seams and road strokes.
    return !outside([&](Point p) { return p.x < clip.x1 - 3; }) &&
           !outside([&](Point p) { return p.x > clip.x2 + 3; }) &&
           !outside([&](Point p) { return p.y < clip.y1 - 3; }) &&
           !outside([&](Point p) { return p.y > clip.y2 + 3; });
}

void draw_line(lv_layer_t* layer, Point a, Point b, lv_color_t color, int width) {
    if (a.x == b.x && a.y == b.y) return;
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.p1 = {static_cast<float>(a.x), static_cast<float>(a.y)};
    line.p2 = {static_cast<float>(b.x), static_cast<float>(b.y)};
    line.color = color;
    line.width = width;
    line.round_start = line.round_end = width > 1;
    lv_draw_line(layer, &line);
}
} // namespace

Point map_screen_point(const MapData& map, const Viewport& view, MapPoint point) {
    return view.screen({double(map.west + point.x), double(map.north + point.y)});
}

void draw_base_map(lv_layer_t* layer, const MapData& map, const Viewport& view, const BaseMapPalette& palette,
                   const UrbanMap& urban) {
    const lv_area_t map_area{0, 0, Viewport::width - 1, Viewport::height - 1};
    const auto& layer_clip = layer->_clip_area;
    const lv_area_t clip{std::max(map_area.x1, layer_clip.x1), std::max(map_area.y1, layer_clip.y1),
                         std::min(map_area.x2, layer_clip.x2), std::min(map_area.y2, layer_clip.y2)};
    if (clip.x1 > clip.x2 || clip.y1 > clip.y2) return;
    lv_draw_rect_dsc_t background;
    lv_draw_rect_dsc_init(&background);
    background.bg_color = lv_color_hex(palette.water);
    lv_draw_rect(layer, &background, &map_area);

    const uint32_t fills[] = {palette.land, palette.water, palette.land};
    const auto screen = [&](MapPoint point) { return map_screen_point(map, view, point); };
    for (size_t level = 0; level < map.fill.size(); ++level) {
        const auto color = lv_color_hex(fills[level]);
        for (const auto& shape : map.fill[level]) {
            std::array points{screen(shape[0]), screen(shape[1]), screen(shape[2])};
            if (!intersects(points, clip)) continue;
            lv_draw_triangle_dsc_t triangle;
            lv_draw_triangle_dsc_init(&triangle);
            triangle.color = color;
            for (size_t i = 0; i < points.size(); ++i) {
                points[i] = {std::round(points[i].x), std::round(points[i].y)};
                triangle.p[i] = {static_cast<float>(points[i].x), static_cast<float>(points[i].y)};
            }
            // Join neighboring triangles on the same pixel grid as the fill.
            lv_draw_triangle(layer, &triangle);
            for (size_t i = 0; i < points.size(); ++i) {
                draw_line(layer, points[i], points[(i + 1) % points.size()], color, 3);
            }
        }
    }

    const auto offset = urban.offset();
    const auto urban_color = lv_color_hex(palette.urban);
    lv_draw_rect_dsc_t urban_fill;
    lv_draw_rect_dsc_init(&urban_fill);
    urban_fill.bg_color = urban_color;
    for (const auto run : urban.runs()) {
        const int y = run.y() + offset.y;
        if (y < clip.y1 || y > clip.y2) continue;
        const int lo = std::max<int>(clip.x1, run.left() + offset.x);
        const int hi = std::min<int>(clip.x2, run.right() + offset.x);
        if (lo > hi) continue;
        const lv_area_t bounds{lo, y, hi, y};
        lv_draw_rect(layer, &urban_fill, &bounds);
    }
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.bg_color = urban_color;
    dot.radius = LV_RADIUS_CIRCLE;
    for (size_t i = 0; i < urban.dot_count(); ++i) {
        const auto point = urban.dots()[i];
        const int x = point.x + offset.x, y = point.y + offset.y, r = UrbanMap::radius;
        if (x + r < clip.x1 || x - r > clip.x2 || y + r < clip.y1 || y - r > clip.y2) continue;
        const lv_area_t bounds{x - r, y - r, x + r, y + r};
        lv_draw_rect(layer, &dot, &bounds);
    }

    const uint32_t roads[] = {palette.minor_road, palette.major_road};
    for (size_t level = view.scale() >= 0.1 ? 0 : 1; level < map.roads.size(); ++level) {
        const auto color = lv_color_hex(roads[level]);
        for (const auto& road : map.roads[level]) {
            const std::array points{screen(road[0]), screen(road[1])};
            if (intersects(points, clip)) draw_line(layer, points[0], points[1], color, 1);
        }
    }
}

int draw_map_node(lv_layer_t* layer, Point point, Role role, const NodePalette& palette) {
    constexpr int margin = 5;
    if (point.x < -margin || point.x >= Viewport::width + margin ||
        point.y < -margin || point.y >= Viewport::height + margin) return 0;
    const int x = std::lround(point.x), y = std::lround(point.y);
    const auto& clip = layer->_clip_area;
    const bool relay = role == Role::Repeater || role == Role::Room;
    const int radius = relay ? 4 : 3;
    if (x + radius < clip.x1 || x - radius > clip.x2 ||
        y + radius < clip.y1 || y - radius > clip.y2) return radius;
    const auto dot = [&](int r, uint32_t color) {
        const lv_area_t area{x - r, y - r, x + r, y + r};
        lv_draw_rect_dsc_t dsc;
        lv_draw_rect_dsc_init(&dsc);
        dsc.bg_color = lv_color_hex(color);
        dsc.radius = r + 1;
        lv_draw_rect(layer, &dsc, &area);
    };
    dot(radius, palette.outline);
    dot(radius - 1, relay ? palette.relay : palette.node);
    if (relay) dot(1, palette.outline);
    return radius;
}

} // namespace meshmon
