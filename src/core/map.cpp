#include "map.hpp"
#include "map_scanline.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <istream>
#include <new>
#include <type_traits>

namespace meshmon {
namespace {
constexpr double pi = 3.14159265358979323846;
constexpr uint32_t world_size = 1u << 20;

uint32_t read_le(std::istream& stream, size_t count) {
    uint32_t value = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto c = stream.get();
        if (c == std::char_traits<char>::eof()) return 0;
        value |= uint32_t(c) << (8 * i);
    }
    return value;
}

using MapTriangle = std::array<MapPoint, 3>;

template<class Shape>
bool read_shape(std::istream& stream, Shape& shape) {
    std::array<unsigned char, std::tuple_size_v<Shape> * 4> bytes;
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) return false;
    for (size_t j = 0; j < shape.size(); ++j) {
        shape[j] = {uint16_t(bytes[4*j] | bytes[4*j+1] << 8), uint16_t(bytes[4*j+2] | bytes[4*j+3] << 8)};
    }
    return true;
}

struct Settlement {
    MapPoint anchor, nw, se;
    uint16_t scale, triangles;
    bool has_anchor() const { return anchor.x != UINT16_MAX || anchor.y != UINT16_MAX; }
};

// The optional trailer follows the last place. Keep the legacy header and
// geometry byte layout so existing maps still validate and load.
class UrbanReader {
public:
    explicit UrbanReader(std::istream& stream) : stream_(stream) {}
    bool header(MapData::Invalid* failure = nullptr) {
        char magic[4];
        if (!stream_.read(magic, sizeof magic)) return false;
        if (std::string_view(magic, sizeof magic) != "URB1") {
            if (failure) *failure = MapData::Invalid::format;
            return false;
        }
        count = read_le(stream_, 2);
        return stream_ && count && count <= UrbanMap::max_areas;
    }
    bool next(Settlement& area, const MapData& map) {
        const auto point = [&]() { return MapPoint{uint16_t(read_le(stream_, 2)), uint16_t(read_le(stream_, 2))}; };
        area = {point(), point(), point(), uint16_t(read_le(stream_, 2)), uint16_t(read_le(stream_, 2))};
        total_ += area.triangles;
        return stream_ && area.scale && total_ <= 30000 &&
               (area.triangles || area.has_anchor()) &&
               (!area.has_anchor() || (area.anchor.x <= map.width && area.anchor.y <= map.height)) &&
               area.nw.x <= area.se.x && area.nw.y <= area.se.y &&
               area.se.x <= map.width && area.se.y <= map.height;
    }
    bool skip(size_t triangles) { return !triangles || bool(stream_.seekg(triangles * 12, std::ios::cur)); }
    bool done() { return stream_.peek() == std::char_traits<char>::eof() && !stream_.bad(); }
    size_t count = 0;

private:
    std::istream& stream_;
    size_t total_ = 0;
};

bool validate_urban(std::istream& stream, const MapData& map, MapData::Invalid* failure) {
    UrbanReader reader(stream);
    if (!reader.header(failure)) return false;
    for (size_t i = 0; i < reader.count; ++i) {
        Settlement area;
        if (!reader.next(area, map)) return false;
        for (size_t j = 0; j < area.triangles; ++j) {
            MapTriangle shape;
            if (!read_shape(stream, shape) || std::any_of(shape.begin(), shape.end(), [&](MapPoint p) {
                return p.x < area.nw.x || p.y < area.nw.y || p.x > area.se.x || p.y > area.se.y;
            })) return false;
        }
    }
    return reader.done();
}

bool read_place(std::istream& stream, const MapData& map, Place& place, char (&name)[63], size_t& length) {
    place.point.x = read_le(stream, 2);
    place.point.y = read_le(stream, 2);
    const auto style = read_le(stream, 1);
    place.tier = style & 0x7f;
    place.urban = (style & 0x80) != 0;
    length = read_le(stream, 1);
    return stream && place.point.x <= map.width && place.point.y <= map.height &&
           place.tier <= 3 && length && length <= sizeof name && stream.read(name, length);
}

bool read_map(std::istream& stream, MapData* result, MapData::Size* size,
              const MapWindow* window = nullptr, const MapData::Size* measured = nullptr,
              MapData::Invalid* failure = nullptr) {
    if (failure) *failure = MapData::Invalid::data;
    char magic[4]{};
    stream.read(magic, sizeof magic);
    if (!stream) return false;
    if (std::string_view(magic, sizeof magic) != "LPM2") {
        if (failure) *failure = MapData::Invalid::format;
        return false;
    }
    MapData next;
    next.west = read_le(stream, 4);
    next.north = read_le(stream, 4);
    next.width = read_le(stream, 2);
    next.height = read_le(stream, 2);
    std::array<size_t, 5> shape_counts{};
    size_t total = 0;
    for (auto& count : shape_counts) {
        count = read_le(stream, 2);
        total += count;
    }
    next.place_count = read_le(stream, 2);
    if (!stream || !next.width || !next.height || next.west > world_size ||
        next.north > world_size || next.west + next.width > world_size ||
        next.north + next.height > world_size || total > 30000 || next.place_count > 200) return false;
    const Point nw = window ? Point{window->nw.x - next.west, window->nw.y - next.north} : Point{};
    const Point se = window ? Point{window->se.x - next.west, window->se.y - next.north} : Point{};
    const auto intersects = [&](uint16_t west, uint16_t north, uint16_t east, uint16_t south) {
        return !window || (west <= se.x && north <= se.y && east >= nw.x && south >= nw.y);
    };
    MapData::Size selected{};
    selected.bounds = {next.west, next.north, next.west + next.width, next.north + next.height};
    const auto read_geometry = [&](auto& target, size_t layer) {
        const auto capacity = measured ? measured->shapes[layer] : shape_counts[layer];
        if (result) target.reserve(capacity);
        for (size_t i = 0; i < shape_counts[layer]; ++i) {
            typename std::decay_t<decltype(target)>::value_type shape;
            if (!read_shape(stream, shape)) return false;
            uint16_t west = UINT16_MAX, north = UINT16_MAX, east = 0, south = 0;
            for (const auto p : shape) {
                if (p.x > next.width || p.y > next.height) return false;
                west = std::min(west, p.x);
                north = std::min(north, p.y);
                east = std::max(east, p.x);
                south = std::max(south, p.y);
            }
            if (!intersects(west, north, east, south)) continue;
            if (++selected.shapes[layer] > capacity) return false;
            selected.point_refs += shape.size();
            if (result) target.push_back(shape);
        }
        return true;
    };
    for (size_t i = 0; i < next.fill.size(); ++i) {
        if (!read_geometry(next.fill[i], i)) return false;
    }
    for (size_t i = 0; i < next.roads.size(); ++i) {
        if (!read_geometry(next.roads[i], i + next.fill.size())) return false;
    }
    next.places_offset = 28 + 12 * (shape_counts[0] + shape_counts[1] + shape_counts[2]) +
                         8 * (shape_counts[3] + shape_counts[4]);
    const auto place_capacity = measured ? measured->places : next.place_count;
    if (result) next.places.reserve(place_capacity);
    bool urban_labels = false;
    for (size_t i = 0; i < next.place_count; ++i) {
        Place place{};
        char name[63];
        size_t length;
        if (!read_place(stream, next, place, name, length)) return false;
        urban_labels |= place.urban;
        if (!intersects(place.point.x, place.point.y, place.point.x, place.point.y)) continue;
        if (++selected.places > place_capacity) return false;
        selected.long_place_names += length > place.name.capacity();
        if (result) {
            place.name.assign(name, length);
            next.places.push_back(std::move(place));
        }
    }
    if (stream.peek() != std::char_traits<char>::eof()) {
        next.urban_offset = stream.tellg();
        if (next.urban_offset <= 0) return false;
        if (measured ? next.urban_offset != measured->urban_offset : !validate_urban(stream, next, failure)) return false;
    } else if (stream.bad() || urban_labels || (measured && measured->urban_offset)) return false;
    selected.urban_offset = next.urban_offset;
    if (result) *result = std::move(next);
    if (size) *size = selected;
    return true;
}
} // namespace

bool MapData::validate(std::istream& stream, Size& size, const MapWindow* window, Invalid* failure) {
    return read_map(stream, nullptr, &size, window, nullptr, failure);
}
bool MapData::load(std::istream& stream) { return read_map(stream, this, nullptr); }
bool MapData::load_window(std::istream& stream, const MapWindow& window, const Size& size) {
    return read_map(stream, this, nullptr, &window, &size);
}
bool MapData::load_places(std::istream& stream) {
    if (!stream.seekg(places_offset)) return false;
    std::vector<Place> next;
    next.reserve(place_count);
    for (size_t i = 0; i < place_count; ++i) {
        Place place{};
        char name[63];
        size_t length;
        if (!read_place(stream, *this, place, name, length)) return false;
        place.name.assign(name, length);
        next.push_back(std::move(place));
    }
    places = std::move(next);
    return true;
}

Point web_mercator(Position position) {
    const auto lat = std::clamp(position.lat, -85.05112878, 85.05112878) * pi / 180;
    return {(position.lon + 180.0) * world_size / 360.0,
            (1 - std::asinh(std::tan(lat)) / pi) * world_size / 2};
}

void Viewport::reset() {
    center_ = web_mercator({58.422, 15.58});
    scale_ = 0.056;
}

bool Viewport::restore(Point center, double scale) {
    if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(scale) ||
        center.x < 0 || center.x > world_size || center.y < 0 || center.y > world_size ||
        scale < min_scale || scale > max_scale) return false;
    center_ = center;
    scale_ = scale;
    return true;  // A saved view may be the original, intentionally unclamped overview.
}

void Viewport::zoom(double factor, Point anchor) {
    const auto before = world(anchor);
    scale_ = std::clamp(scale_ * factor, min_scale, max_scale);
    const auto after = world(anchor);
    center_.x += before.x - after.x;
    center_.y += before.y - after.y;
    pan(0, 0);
}

void Viewport::pan(double dx, double dy) {
    const auto low = web_mercator({59.22, 13.55});
    const auto high = web_mercator({57.65, 17.65});
    const auto clamp_center = [](double value, double a, double b, double radius) {
        if (a + radius >= b - radius) return (a + b) / 2;
        return std::clamp(value, a + radius, b - radius);
    };
    center_.x = clamp_center(center_.x - dx / scale_, low.x, high.x, width / (2 * scale_));
    center_.y = clamp_center(center_.y - dy / scale_, low.y, high.y, height / (2 * scale_));
}

Point Viewport::screen(Point world) const {
    return {(world.x - center_.x) * scale_ + width / 2.0,
            (world.y - center_.y) * scale_ + height / 2.0};
}

Point Viewport::world(Point screen) const {
    return {center_.x + (screen.x - width / 2.0) / scale_,
            center_.y + (screen.y - height / 2.0) / scale_};
}

void UrbanMap::release() {
    std::vector<Run>{}.swap(runs_);
    source_count_ = polygon_count_ = dot_count_ = 0;
    path_.clear();
    scale_ = 0;
    offset_ = {};
    reduced_ = false;
}

bool UrbanMap::covers(const Viewport& view) const {
    return scale_ == view.scale() && window_.contains({view.world({-radius, -radius}),
                                                       view.world({Viewport::width + radius, Viewport::height + radius})});
}

bool UrbanMap::add_run(size_t first, size_t& max_runs, int y, int left, int right) {
    if (!runs_.capacity()) {
        if (!max_runs) return false;
        try {
            runs_.reserve(max_runs);
        } catch (const std::bad_alloc&) {
            // A failed polygon allocation must leave the fixed dot cache usable.
            max_runs = 0;
            return false;
        }
    }
    // Merge within this settlement only, so a group that exceeds the budget
    // can be discarded without leaving partial shapes or touching other towns.
    const auto begin = runs_.begin() + first;
    auto front = std::lower_bound(begin, runs_.end(), Run(y, left, -margin));
    if (front != begin && (front - 1)->y() == y && (front - 1)->right() >= left - 1) --front;
    auto last = front;
    for (; last != runs_.end() && last->y() == y && last->left() <= right + 1; ++last) {
        left = std::min(left, last->left());
        right = std::max(right, last->right());
    }
    if (front == last) {
        if (runs_.size() == max_runs) return false;
        runs_.insert(front, Run(y, left, right));
    } else {
        *front = Run(y, left, right);
        runs_.erase(front + 1, last);
    }
    return true;
}

bool UrbanMap::project(const char* path, const MapData& map, const Viewport& view, size_t max_runs,
                       const char** failure) {
    const auto fail = [&](const char* stage) {
        if (failure) *failure = stage;
        release();
        return false;
    };
    max_runs = std::min(max_runs, size_t{UINT16_MAX});
    if (!map.urban_offset) {
        release();
        return true;
    }
    const auto scale = view.scale();
    const auto center = view.center();
    const auto pixel = [scale](double value) { return std::lround(value * scale); };
    if (path_ == path && covers(view) && runs_.capacity() <= max_runs &&
        (!reduced_ || runs_.capacity() == max_runs)) {
        offset_ = {int32_t(pixel(center_.x) - pixel(center.x)), int32_t(pixel(center_.y) - pixel(center.y))};
        return true;
    }
    release();
    static_assert(Viewport::width + 2 * margin < 1024);
    constexpr ScanClip clip{-margin, -margin, Viewport::width + margin, Viewport::height + margin};
    const MapWindow window{view.world({clip.x1 - 1., clip.y1 - 1.}),
                           view.world({clip.x2 + 1., clip.y2 + 1.})};
    const MapWindow local{{window.nw.x - map.west, window.nw.y - map.north},
                          {window.se.x - map.west, window.se.y - map.north}};
    const auto project = [&](MapPoint p) {
        return Offset{int32_t(pixel(map.west + p.x) - pixel(center.x) + Viewport::width / 2),
                      int32_t(pixel(map.north + p.y) - pixel(center.y) + Viewport::height / 2)};
    };
    std::ifstream file(path, std::ios::binary);
    if (!file) return fail("open");
    if (!file.seekg(map.urban_offset)) return fail("seek");
    UrbanReader reader(file);
    if (!reader.header()) return fail("URB1 header");
    source_count_ = reader.count;
    for (size_t i = 0; i < reader.count; ++i) {
        Settlement area;
        if (!reader.next(area, map)) return fail("settlement record");
        const bool polygon = area.triangles && scale * 1000 >= area.scale;
        bool full = false;
        if (polygon && area.nw.x <= local.se.x && area.nw.y <= local.se.y &&
            area.se.x >= local.nw.x && area.se.y >= local.nw.y) {
            const size_t first = runs_.size();
            for (size_t j = 0; j < area.triangles; ++j) {
                MapTriangle shape;
                if (!read_shape(file, shape)) return fail("triangle read");
                scan_triangle(project(shape[0]), project(shape[1]), project(shape[2]), clip,
                              [&](int y, int left, int right) {
                    if (!full) full = !add_run(first, max_runs, y, left, right);
                });
                if (full) {
                    runs_.erase(runs_.begin() + first, runs_.end());
                    if (!reader.skip(area.triangles - j - 1)) return fail("triangle skip");
                    reduced_ = true;
                    break;
                }
            }
            if (runs_.size() > first) polygon_ends_[polygon_count_++] = static_cast<uint16_t>(runs_.size());
        } else if (!reader.skip(area.triangles)) return fail("settlement skip");
        if ((!polygon || full) && area.has_anchor()) {
            const auto p = project(area.anchor);
            if (clip.x1 <= p.x && p.x <= clip.x2 && clip.y1 <= p.y && p.y <= clip.y2) {
                dots_[dot_count_++] = {int16_t(p.x), int16_t(p.y)};
            }
        }
    }
    if (!reader.done()) return fail("trailing data");
    try {
        path_ = path;
    } catch (const std::bad_alloc&) {
        // Drawing can proceed even without a path key for reusing the projection.
    }
    scale_ = scale;
    window_ = window;
    center_ = center;
    return true;
}
} // namespace meshmon
