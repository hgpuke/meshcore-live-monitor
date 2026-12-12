#include "strip_map.hpp"
#include "memory.hpp"
#include "presentation/traffic_graphics.hpp"

#include <algorithm>
#include <cmath>

using namespace meshmon;

namespace {
bool ordered(MapPoint a, MapPoint b) {
    return a.x < b.x || (a.x == b.x && a.y < b.y);
}

bool index_allocation_fits(size_t bytes, size_t* heap_needed) {
    if (!bytes || (heap_caps_get_largest_free_block(internal) >= bytes &&
                   heap_caps_get_free_size(internal) >= bytes + 12 * 1024)) return true;
    if (heap_needed) *heap_needed = bytes;
    return false;
}

template<class Groups>
void collect_vertices(const Groups& groups, std::vector<MapPoint>& vertices) {
    for (const auto& group : groups) {
        for (const auto& shape : group) vertices.insert(vertices.end(), shape.begin(), shape.end());
    }
}

template<class Sources, class Indices, class Vertices>
bool index_shapes(Sources& sources, Indices& indices, const Vertices& vertices, size_t* heap_needed) {
    for (size_t group = 0; group < sources.size(); ++group) {
        auto& source = sources[group];
        auto& indexed = indices[group];
        if (!index_allocation_fits(source.size() * sizeof(typename Indices::value_type::value_type), heap_needed)) return false;
        indexed.reserve(source.size());
        for (const auto& shape : source) {
            typename Indices::value_type::value_type ids;
            for (size_t i = 0; i < shape.size(); ++i) {
                const auto vertex = std::lower_bound(vertices.begin(), vertices.end(), shape[i],
                    [](const auto& entry, MapPoint point) { return ordered(entry.source, point); });
                ids[i] = static_cast<uint16_t>(vertex - vertices.begin());
            }
            indexed.push_back(ids);
        }
        // The indices replace the corresponding LPM2 geometry in RAM.
        typename Sources::value_type{}.swap(source);
    }
    return true;
}

constexpr int fraction_bits = 12;
constexpr int fractional = 1 << fraction_bits;

struct Edge {
    int x, y, step;
    template<class P>
    Edge(P a, P b) : x(a.x * fractional), y(a.y),
        step(a.y == b.y ? 0 : (b.x - a.x) * fractional / (b.y - a.y)) {}
    int at(int row) const { return x + (row - y) * step; }
};

template<class Pixel, class Span>
void fill_triangle(Pixel a, Pixel b, Pixel c, const lv_area_t& clip, Span span, uint16_t color) {
    if (std::min({a.x, b.x, c.x}) > clip.x2 || std::max({a.x, b.x, c.x}) < clip.x1) return;
    if (a.y > b.y) std::swap(a, b);
    if (b.y > c.y) std::swap(b, c);
    if (a.y > b.y) std::swap(a, b);
    const int top = std::max<int>(clip.y1, a.y), bottom = std::min<int>(clip.y2, c.y);
    if (top > bottom || a.y == c.y) return;
    const Edge left_or_right(a, c), upper(a, b), lower(b, c);
    for (int y = top; y <= bottom; ++y) {
        const int x1 = left_or_right.at(y), x2 = (y < b.y || b.y == c.y ? upper : lower).at(y);
        // Use the same edge evaluation on both sides of a shared edge.
        // Round both span ends the same way so adjacent triangles meet.
        const int lo = std::max<int>(clip.x1, (std::min(x1, x2) + fractional / 2) >> fraction_bits);
        const int hi = std::min<int>(clip.x2, (std::max(x1, x2) + fractional / 2) >> fraction_bits);
        if (lo <= hi) span(y, lo, hi, color);
    }
}
} // namespace

bool StripMap::load(MapData& map, bool detail, size_t* heap_needed) {
    std::vector<MapPoint> points;
    size_t count = 0;
    for (const auto& group : map.fill) count += group.size() * 3;
    for (const auto& group : map.roads) count += group.size() * 2;
    if (!index_allocation_fits(count * sizeof(MapPoint), heap_needed)) return false;
    points.reserve(count);
    collect_vertices(map.fill, points);
    collect_vertices(map.roads, points);
    std::sort(points.begin(), points.end(), ordered);
    points.erase(std::unique(points.begin(), points.end(), [](MapPoint a, MapPoint b) {
        return a.x == b.x && a.y == b.y;
    }), points.end());
    if (points.size() > size_t{UINT16_MAX} + 1) return false;
    if (!index_allocation_fits(points.size() * sizeof(Vertex), heap_needed)) return false;

    detail_ = detail;
    west_ = map.west;
    north_ = map.north;
    width_ = map.width;
    height_ = map.height;
    vertices_.reserve(points.size());
    for (const auto point : points) vertices_.push_back({point, {}});
    std::vector<MapPoint>{}.swap(points);
    return index_shapes(map.fill, fill_, vertices_, heap_needed) && index_shapes(map.roads, roads_, vertices_, heap_needed);
}

void StripMap::project(const Viewport& view) {
    const auto origin = view.screen({double(west_), double(north_)});
    const double scale = view.scale();
    minor_roads_ = scale >= 0.1;
    static_assert(UINT16_MAX * Viewport::max_scale / 2 + 1 <= INT16_MAX);
    // Keep the 16-bit cache centered on the sheet; its screen offset may be
    // larger than int16_t when the viewport is zoomed in or far from the sheet.
    offset_x_ = std::lround(origin.x + width_ * scale / 2);
    offset_y_ = std::lround(origin.y + height_ * scale / 2);
    for (auto& vertex : vertices_) {
        vertex.screen = {static_cast<int16_t>(std::lround(origin.x + vertex.source.x * scale) - offset_x_),
                         static_cast<int16_t>(std::lround(origin.y + vertex.source.y * scale) - offset_y_)};
    }
}

void StripMap::fill_strip(lv_layer_t* layer, const lv_area_t& clip, const BaseMapPalette& palette) const {
    // LVGL's RGB565 partial buffer is idle here. Finish earlier paint tasks
    // (e.g. the screen background) before writing the opaque basemap into it.
    while (layer->draw_task_head) lv_draw_dispatch();
    const auto* buffer = layer->draw_buf;
    auto* data = reinterpret_cast<uint16_t*>(buffer->data);
    const auto stride = buffer->header.stride / sizeof(uint16_t);
    const int x0 = layer->buf_area.x1, y0 = layer->buf_area.y1;
    const auto span = [&](int y, int lo, int hi, uint16_t color) {
        auto* pixel = data + (y - y0) * stride + (lo - x0);
        std::fill_n(pixel, hi - lo + 1, color);
    };

    const auto water = lv_color_to_u16(lv_color_hex(palette.water));
    const auto land = lv_color_to_u16(lv_color_hex(palette.land));
    const auto background = detail_ ? land : water;
    for (int y = clip.y1; y <= clip.y2; ++y) span(y, clip.x1, clip.x2, background);
    const uint16_t colors[]{detail_ ? lv_color_to_u16(lv_color_hex(palette.park)) : land, water, land};
    const lv_area_t local_clip{clip.x1 - offset_x_, clip.y1 - offset_y_,
                               clip.x2 - offset_x_, clip.y2 - offset_y_};
    const auto local_span = [&](int y, int lo, int hi, uint16_t color) {
        span(y + offset_y_, lo + offset_x_, hi + offset_x_, color);
    };
    for (size_t group = 0; group < fill_.size(); ++group) {
        for (const auto& shape : fill_[group]) {
            if (detail_ && group == 2 && (shape[0] == shape[1] || shape[1] == shape[2])) continue;
            fill_triangle(vertices_[shape[0]].screen, vertices_[shape[1]].screen, vertices_[shape[2]].screen,
                          local_clip, local_span, colors[group]);
        }
    }
}

void StripMap::draw(lv_layer_t* layer, const BaseMapPalette& palette) const {
    const auto& area = layer->_clip_area;
    const lv_area_t clip{std::max<int32_t>(0, area.x1), std::max<int32_t>(0, area.y1),
                         std::min<int32_t>(Viewport::width - 1, area.x2),
                         std::min<int32_t>(Viewport::height - 1, area.y2)};
    if (clip.x1 > clip.x2 || clip.y1 > clip.y2) return;
    fill_strip(layer, clip, palette);

    const auto draw_segment = [&](uint16_t from, uint16_t to, uint32_t color, int width = 1) {
        const auto a = vertices_[from].screen, b = vertices_[to].screen;
        const int ax = a.x + offset_x_, ay = a.y + offset_y_;
        const int bx = b.x + offset_x_, by = b.y + offset_y_;
        if (std::min(ax, bx) > clip.x2 + width || std::max(ax, bx) < clip.x1 - width ||
            std::min(ay, by) > clip.y2 + width || std::max(ay, by) < clip.y1 - width) return;
        graphics::line(layer, {double(ax), double(ay)}, {double(bx), double(by)}, color, width);
    };
    if (detail_) {
        for (const auto& edge : fill_[2]) {
            if (edge[0] == edge[1]) draw_segment(edge[0], edge[2], palette.district);
            else if (edge[1] == edge[2]) draw_segment(edge[0], edge[1], palette.waterway, 2);
        }
    }
    const uint32_t colors[]{detail_ ? palette.rail : palette.minor_road, palette.major_road};
    for (size_t group = detail_ || minor_roads_ ? 0 : 1; group < roads_.size(); ++group) {
        for (const auto& road : roads_[group]) draw_segment(road[0], road[1], colors[group]);
    }
}
