#pragma once

#include "presentation/traffic_graphics.hpp"

#include <array>
#include <bitset>

class TrafficView {
public:
    void attach(lv_obj_t* object);
    void detach();
    uint32_t capacity_drops() const { return capacity_drops_; }
    void on_link(const meshmon::Link& link, const meshmon::Viewport& view, int64_t now);
    void navigate(const meshmon::Viewport& view, bool redraw = true);
    bool navigating() const { return nav_cursor_ < cols * rows; }
    void damage_marker(meshmon::Point point);
    bool advance(int64_t now);
    void draw_links(lv_layer_t* layer, bool dark) const;
    void draw_pulses(lv_layer_t* layer, bool dark) const;

private:
    struct CachedPoint {
        float x = 0, y = 0;
        static CachedPoint from(meshmon::Point p) { return {float(p.x), float(p.y)}; }
        operator meshmon::Point() const { return {x, y}; }
    };
    struct Stroke {
        const meshmon::Node* from = nullptr;
        const meshmon::Node* to = nullptr;
        CachedPoint world_a, world_b, a, b;
        uint64_t event = 0;
        int64_t start = 0;
        meshmon::Evidence evidence{};
    };

    static constexpr int cols = meshmon::Viewport::width / meshmon::graphics::tile_width;
    static constexpr int rows = meshmon::Viewport::height / meshmon::graphics::tile_height;
    static_assert(cols * meshmon::graphics::tile_width == meshmon::Viewport::width);
    static_assert(rows * meshmon::graphics::tile_height == meshmon::Viewport::height);

    void draw_links_in_clip(lv_layer_t* layer, bool dark) const;
    void damage(const lv_area_t& area);
    void damage(const Stroke& stroke, bool trace);
    std::array<Stroke, 48> traces_{};
    std::array<Stroke, 12> trails_{};
    std::bitset<cols * rows> dirty_{};
    lv_obj_t* object_ = nullptr;
    int64_t now_ = 0;
    size_t cursor_ = 0;
    size_t nav_cursor_ = cols * rows;
    uint32_t capacity_drops_ = 0;
};
