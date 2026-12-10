#include "map.hpp"

#include <algorithm>
#include <cmath>
#include <istream>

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
} // namespace

bool MapData::load(std::istream& stream) {
    char magic[4]{};
    stream.read(magic, sizeof magic);
    if (!stream || std::string_view(magic, sizeof magic) != "LPM1") return false;
    MapData next;
    next.west = read_le(stream, 4);
    next.north = read_le(stream, 4);
    next.width = read_le(stream, 2);
    next.height = read_le(stream, 2);
    std::array<size_t, 4> shape_counts{};
    size_t total = 0;
    for (auto& count : shape_counts) {
        count = read_le(stream, 2);
        total += count;
    }
    const auto place_count = read_le(stream, 2);
    const auto flags = read_le(stream, 2);
    if (!stream || !next.width || !next.height || next.west > world_size ||
        next.north > world_size || next.west + next.width > world_size ||
        next.north + next.height > world_size || total > 30000 || place_count > 200 || flags > 1) return false;
    next.osm = flags == 1;
    const auto point = [&](MapPoint& location) {
        location.x = read_le(stream, 2);
        location.y = read_le(stream, 2);
        return stream.good() && location.x <= next.width && location.y <= next.height;
    };
    const auto read_geometry = [&](auto& target, size_t count) {
        target.resize(count);
        for (auto& shape : target) for (auto& p : shape) if (!point(p)) return false;
        return true;
    };
    for (size_t i = 0; i < 2; ++i) {
        if (!read_geometry(next.fill[i], shape_counts[i])) return false;
    }
    for (size_t i = 0; i < 2; ++i) {
        if (!read_geometry(next.roads[i], shape_counts[i + 2])) return false;
    }
    next.places.reserve(place_count);
    for (size_t i = 0; i < place_count; ++i) {
        Place place{};
        if (!point(place.point)) return false;
        place.tier = read_le(stream, 1);
        const auto length = read_le(stream, 1);
        if (!stream || place.tier > 3 || !length || length > 63) return false;
        place.name.resize(length);
        if (!stream.read(place.name.data(), length)) return false;
        next.places.push_back(std::move(place));
    }
    if (stream.peek() != std::char_traits<char>::eof() || stream.bad()) return false;
    *this = std::move(next);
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

void Viewport::zoom(double factor, Point anchor) {
    const auto before = world(anchor);
    scale_ = std::clamp(scale_ * factor, 0.046, 0.46);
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
} // namespace meshmon
