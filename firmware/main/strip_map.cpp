#include "strip_map.hpp"
#include "memory.hpp"
#include "core/map_scanline.hpp"
#include "presentation/traffic_graphics.hpp"

#include <algorithm>
#include <cmath>
#include <istream>
#include <new>

using namespace meshmon;

namespace {
constexpr size_t render_reserve = 12 * 1024;

bool ordered(MapPoint a, MapPoint b) {
    return a.x < b.x || (a.x == b.x && a.y < b.y);
}

bool allocation_fits(size_t bytes, size_t block, StripMap::HeapCheck* failure) {
    if (!bytes) return true;
    const auto caps = map_heap();
    const StripMap::HeapCheck heap{heap_caps_get_free_size(caps), bytes + render_reserve,
                                  heap_caps_get_largest_free_block(caps), block};
    if (heap.free >= heap.required && heap.largest >= heap.block) return true;
    if (failure) *failure = heap;
    return false;
}

template<class Groups>
void collect_vertices(const Groups& groups, std::vector<MapPoint>& vertices) {
    for (const auto& group : groups) {
        for (const auto& shape : group) vertices.insert(vertices.end(), shape.begin(), shape.end());
    }
}

template<class Sources, class Indices, class Vertices>
bool index_shapes(Sources& sources, Indices& indices, const Vertices& vertices, StripMap::HeapCheck* heap) {
    for (size_t group = 0; group < sources.size(); ++group) {
        auto& source = sources[group];
        auto& indexed = indices[group];
        const auto bytes = source.size() * sizeof(typename Indices::value_type::value_type);
        if (!allocation_fits(bytes, bytes, heap)) return false;
        indexed.reserve(source.size());
        for (const auto& shape : source) {
            typename Indices::value_type::value_type ids;
            for (size_t i = 0; i < shape.size(); ++i) {
                const auto vertex = std::lower_bound(vertices.begin(), vertices.end(), shape[i], ordered);
                ids[i] = static_cast<uint16_t>(vertex - vertices.begin());
            }
            indexed.push_back(ids);
        }
        // The indices replace the corresponding LPM2 geometry in RAM.
        typename Sources::value_type{}.swap(source);
    }
    return true;
}

} // namespace

bool StripMap::input_fits(const MapData::Size& size, HeapCheck& heap) {
    const size_t places = size.places * sizeof(Place);
    const size_t names = size.long_place_names * 64; // LPM2 limits names to 63 bytes plus NUL.
    const size_t bytes = size.point_refs * sizeof(MapPoint) + places + names;
    size_t block = std::max(places, names ? size_t{64} : 0);
    for (size_t group = 0; group < size.shapes.size(); ++group) {
        block = std::max(block, size.shapes[group] * (group < 3 ? 3 : 2) * sizeof(MapPoint));
    }
    return allocation_fits(bytes, block, &heap);
}

bool StripMap::load_region(std::istream& file, const char* path, const MapData::Size& size, MapData& map) try {
    HeapCheck heap{};
    if (!input_fits(size, heap)) {
        ESP_LOGW(tag, "Regional map insufficient heap for %s: free=%zu/%zu largest=%zu/%zu",
                 path, heap.free, heap.required, heap.largest, heap.block);
        return false;
    }
    file.clear();
    file.seekg(0);
    if (!map.load(file)) {
        ESP_LOGW(tag, "Regional map invalid data on load: %s", path);
        return false;
    }
    // Measure each real index allocation with the input already in memory.
    // In particular, projected vertices are stored once per unique point.
    if (load(map, false, &heap)) return true;
    if (heap.block) {
        ESP_LOGW(tag, "Regional map insufficient heap while building index for %s: free=%zu/%zu largest=%zu/%zu",
                 path, heap.free, heap.required, heap.largest, heap.block);
    } else {
        ESP_LOGW(tag, "Regional map exceeds index range: %s", path);
    }
    return false;
} catch (const std::bad_alloc&) {
    ESP_LOGW(tag, "Regional map allocation failed for %s: free=%zu largest=%zu", path,
             heap_caps_get_free_size(internal), heap_caps_get_largest_free_block(internal));
    return false;
}

bool StripMap::load(MapData& map, bool detail, HeapCheck* heap) {
    std::vector<MapPoint> points;
    size_t count = 0;
    for (const auto& group : map.fill) count += group.size() * 3;
    for (const auto& group : map.roads) count += group.size() * 2;
    const auto source_bytes = count * sizeof(MapPoint);
    if (!allocation_fits(source_bytes, source_bytes, heap)) return false;
    points.reserve(count);
    collect_vertices(map.fill, points);
    collect_vertices(map.roads, points);
    std::sort(points.begin(), points.end(), ordered);
    points.erase(std::unique(points.begin(), points.end(), [](MapPoint a, MapPoint b) {
        return a.x == b.x && a.y == b.y;
    }), points.end());
    if (points.size() > size_t{UINT16_MAX} + 1) return false;
    // Drop the raw triangles and lines before reserving projected vertices.
    // The sorted points still supply the exact same indices for every shape.
    if (!index_shapes(map.fill, fill_, points, heap) || !index_shapes(map.roads, roads_, points, heap)) return false;
    const auto vertex_bytes = points.size() * sizeof(Vertex);
    if (!allocation_fits(vertex_bytes, vertex_bytes, heap)) return false;

    detail_ = detail;
    west_ = map.west;
    north_ = map.north;
    width_ = map.width;
    height_ = map.height;
    vertices_.reserve(points.size());
    for (const auto point : points) vertices_.push_back({point, {}});
    return true;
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

void StripMap::fill_strip(lv_layer_t* layer, const lv_area_t& clip, const BaseMapPalette& palette,
                          const UrbanMap& urban, SettlementDraw* drawn) const {
    // LVGL's RGB565 partial buffer is idle here. Finish earlier paint tasks
    // (e.g. the screen background) before writing the opaque basemap into it.
    while (layer->draw_task_head) lv_draw_dispatch();
    const auto* buffer = layer->draw_buf;
    auto* data = reinterpret_cast<uint16_t*>(buffer->data);
    const auto stride = buffer->header.stride / sizeof(uint16_t);
    const int x0 = layer->buf_area.x1, y0 = layer->buf_area.y1;
    const auto at = [&](int y, int x) { return data + (y - y0) * stride + (x - x0); };
    const auto span = [&](int y, int lo, int hi, uint16_t color) { std::fill_n(at(y, lo), hi - lo + 1, color); };

    const auto water = lv_color_to_u16(lv_color_hex(palette.water));
    const auto land = lv_color_to_u16(lv_color_hex(palette.land));
    const auto background = detail_ ? land : water;
    for (int y = clip.y1; y <= clip.y2; ++y) span(y, clip.x1, clip.x2, background);
    const uint16_t colors[]{detail_ ? lv_color_to_u16(lv_color_hex(palette.park)) : land, water, land};
    const ScanClip local_clip{clip.x1 - offset_x_, clip.y1 - offset_y_,
                               clip.x2 - offset_x_, clip.y2 - offset_y_};
    const auto local_span = [&](int y, int lo, int hi, uint16_t color) {
        span(y + offset_y_, lo + offset_x_, hi + offset_x_, color);
    };
    const auto urban_color = lv_color_to_u16(lv_color_hex(palette.urban));
    const auto urban_offset = urban.offset();
    const auto urban_span = [&](UrbanMap::Run run, auto paint) {
        const int y = run.y() + urban_offset.y;
        if (y < clip.y1 || y > clip.y2) return;
        const int lo = std::max<int>(clip.x1, run.left() + urban_offset.x);
        const int hi = std::min<int>(clip.x2, run.right() + urban_offset.x);
        if (lo <= hi) paint(y, lo, hi);
    };
    const auto draw_urban = [&] {
        for (const auto run : urban.runs()) {
            urban_span(run, [&](int y, int lo, int hi) { span(y, lo, hi, urban_color); });
        }
    };
    if (detail_) draw_urban();
    for (size_t group = 0; group < fill_.size(); ++group) {
        for (const auto& shape : fill_[group]) {
            if (detail_ && group == 2 && (shape[0] == shape[1] || shape[1] == shape[2])) continue;
            scan_triangle(vertices_[shape[0]].screen, vertices_[shape[1]].screen, vertices_[shape[2]].screen,
                          local_clip, [&](int y, int lo, int hi) { local_span(y, lo, hi, colors[group]); });
        }
    }
    if (!detail_) draw_urban();
    if (drawn) {
        // Check the pixels that survived water/park fills. Count each polygon
        // once even when the map is refreshed in multiple partial strips.
        size_t first = 0;
        for (size_t i = 0; i < urban.polygon_count(); ++i) {
            const auto end = urban.polygon_end(i);
            for (size_t j = first; j < end && !drawn->polygons.test(i); ++j) {
                urban_span(urban.runs()[j], [&](int y, int lo, int hi) {
                    if (std::find(at(y, lo), at(y, hi) + 1, urban_color) != at(y, hi) + 1) drawn->polygons.set(i);
                });
            }
            first = end;
        }
    }
    for (size_t i = 0; i < urban.dot_count(); ++i) {
        const auto point = urban.dots()[i];
        const int x = point.x + urban_offset.x, y = point.y + urban_offset.y;
        for (int dy = -UrbanMap::radius; dy <= UrbanMap::radius; ++dy) {
            if (y + dy < clip.y1 || y + dy > clip.y2) continue;
            const int dx = UrbanMap::radius - (std::abs(dy) == UrbanMap::radius);
            const int lo = std::max<int>(clip.x1, x - dx), hi = std::min<int>(clip.x2, x + dx);
            if (lo <= hi) {
                span(y + dy, lo, hi, urban_color);
                if (drawn) drawn->dots.set(i);
            }
        }
    }
}

void StripMap::draw(lv_layer_t* layer, const BaseMapPalette& palette, const UrbanMap& urban,
                    SettlementDraw* drawn) const {
    const auto& area = layer->_clip_area;
    const lv_area_t clip{std::max<int32_t>(0, area.x1), std::max<int32_t>(0, area.y1),
                         std::min<int32_t>(Viewport::width - 1, area.x2),
                         std::min<int32_t>(Viewport::height - 1, area.y2)};
    if (clip.x1 > clip.x2 || clip.y1 > clip.y2) return;
    fill_strip(layer, clip, palette, urban, drawn);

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
