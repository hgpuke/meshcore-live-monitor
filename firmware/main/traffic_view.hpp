#pragma once

#include "presentation/traffic_graphics.hpp"

#include <array>
#include <bitset>

class TrafficView {
public:
    void attach(lv_obj_t* object);
    void detach();
    uint32_t capacity_drops() const { return trace_rejections_ + animation_rejections_; }
    uint32_t trace_rejections() const { return trace_rejections_; }
    uint32_t animation_rejections() const { return animation_rejections_; }
    void on_link(const meshmon::Link& link, const meshmon::Viewport& view, int64_t now);
    void navigate(const meshmon::Viewport& view, bool redraw = true);
    explicit TrafficView(const meshmon::Registry& registry) : registry_(registry) {}
    bool navigating() const { return nav_cursor_ < cols * rows; }
    void damage_marker(meshmon::Point point);
    bool advance(int64_t now, size_t navigation_tile_rows = 1);
    void draw_links(lv_layer_t* layer, bool dark) const;
    void draw_pulses(lv_layer_t* layer, bool dark) const;

private:
    struct CachedPoint {
        float x = 0, y = 0;
        static CachedPoint from(meshmon::Point p) { return {float(p.x), float(p.y)}; }
        operator meshmon::Point() const { return {x, y}; }
    };
    struct Stroke {
        uint64_t event = 0;
        meshmon::NodeId from = 0;
        meshmon::NodeId to = 0;
        CachedPoint a, b;
        uint32_t start = 0;
        meshmon::Evidence evidence{};
    };

    static constexpr int cols = meshmon::Viewport::width / meshmon::graphics::tile_width;
    static constexpr int rows = meshmon::Viewport::height / meshmon::graphics::tile_height;
    static_assert(cols * meshmon::graphics::tile_width == meshmon::Viewport::width);
    static_assert(rows * meshmon::graphics::tile_height == meshmon::Viewport::height);

    void damage(const lv_area_t& area);
    void damage(const Stroke& stroke, bool trace);
    const meshmon::Registry& registry_;
    std::array<Stroke, 512> traces_{};
    std::array<Stroke, 32> trails_{};
    std::bitset<cols * rows> dirty_{};
    lv_obj_t* object_ = nullptr;
    int64_t now_ = 0;
    size_t cursor_ = 0;
    size_t nav_cursor_ = cols * rows;
    uint32_t trace_rejections_ = 0, animation_rejections_ = 0;
};
