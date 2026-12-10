#pragma once

#include "core/map.hpp"
#include "core/source.hpp"
#include "core/traffic.hpp"

#include <lvgl.h>
#include <deque>

namespace meshmon {

class Scene {
public:
    Scene(const Registry& registry, const MapData& map);
    ~Scene();
    void on_link(const Link& link, int64_t now_ms);
    void frame(int64_t now_ms, SourceState state, bool live, const TrafficStats& stats);
    void reset();
    void clear();
    void pan(double x, double y);
    void zoom(double factor, Point anchor = {240, 144});
    void select(Point screen);
    void toggle_theme();
    size_t trail_count() const { return paths_.size(); }

private:
    struct Trail {
        Link link;
        int64_t start_ms;
    };

    struct Trace {
        Link link;
        Point from, to; // Web Mercator coordinates at the time of the observation.
        int64_t last_activity_ms;
    };

    void update_trace(const Link& link, int64_t now_ms);
    Point point(MapPoint point) const;
    void draw_map(lv_layer_t* layer) const;
    void draw_status(lv_layer_t* layer) const;

    const Registry& registry_;
    const MapData& map_;
    const Node* selected_ = nullptr;
    Viewport view_;
    std::deque<Trail> paths_;
    std::deque<Trace> traces_;
    lv_obj_t* map_object_;
    lv_obj_t* status_object_;
    lv_font_t* detail_font_ = nullptr;
    lv_font_t* place_font_ = nullptr;
    lv_font_t* main_font_ = nullptr;
    int64_t time_ms_ = 0;
    uint64_t revision_ = 0;
    TrafficStats stats_{};
    SourceState state_ = SourceState::Off;
    bool live_ = false;
    bool dark_theme_ = false;
};

} // namespace meshmon
