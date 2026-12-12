#include "traffic_graphics.hpp"
#include "src/draw/lv_draw_private.h"
#include "src/draw/sw/lv_draw_sw.h"
#include "src/draw/sw/blend/lv_draw_sw_blend_private.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace meshmon::graphics {
namespace {
constexpr lv_area_t viewport{0, 0, Viewport::width, Viewport::height};
constexpr double short_trace_px = 14;

int px(double value) { return static_cast<int>(std::lround(value)); }

bool clip_line(Point a, Point b, const lv_area_t& area, int margin, double& first, double& last) {
    const auto clip_axis = [&](double start, double end, int lo, int hi) {
        if (start == end) return start >= lo - margin && start <= hi + margin;
        const double enter = (lo - margin - start) / (end - start);
        const double exit = (hi + margin - start) / (end - start);
        const auto [low, high] = std::minmax(enter, exit);
        first = std::max(first, low);
        last = std::min(last, high);
        return first < last;
    };
    return clip_axis(a.x, b.x, area.x1, area.x2) && clip_axis(a.y, b.y, area.y1, area.y2);
}

} // namespace

bool line_intersects(Point a, Point b, const lv_area_t& area, int margin) {
    double first = 0, last = 1;
    return clip_line(a, b, area, margin, first, last);
}

namespace {
template<class Submit>
bool line_parts(const lv_area_t& clip, Point a, Point b, uint32_t color, int width,
                uint8_t opa, int dash, const Submit& submit) {
    if (opa < 3 || (a.x == b.x && a.y == b.y)) return false;
    double first = 0, last = 1;
    if (!clip_line(a, b, clip, width + 1, first, last)) return false;
    if (dash > 0) {
        const double length = std::hypot(b.x - a.x, b.y - a.y);
        const int period = dash + 5;
        bool drawn = false;
        for (double offset = std::floor(first * length / period) * period;
             offset < last * length; offset += period) {
            const auto ease = [&](double distance) {
                return Point{a.x + (b.x - a.x) * distance / length, a.y + (b.y - a.y) * distance / length};
            };
            drawn |= line_parts(clip, ease(offset), ease(std::min(offset + dash, length)), color, width, opa, 0, submit);
        }
        return drawn;
    }
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.p1 = {static_cast<float>(a.x), static_cast<float>(a.y)};
    dsc.p2 = {static_cast<float>(b.x), static_cast<float>(b.y)};
    dsc.color = lv_color_hex(color);
    dsc.width = width;
    dsc.opa = opa;
    dsc.round_start = dsc.round_end = width > 1;
    submit(dsc);
    return true;
}

template<class Submit>
void trace_ring(Point center, int radius, int width, uint32_t color, bool verified, const Submit& submit) {
    lv_draw_arc_dsc_t dsc;
    lv_draw_arc_dsc_init(&dsc);
    dsc.center = {px(center.x), px(center.y)};
    dsc.radius = radius;
    dsc.width = width;
    dsc.color = lv_color_hex(color);
    const int step = verified ? 360 : 90;
    const int sweep = verified ? 360 : 52;
    for (int angle = 0; angle < 360; angle += step) {
        dsc.start_angle = angle;
        dsc.end_angle = angle + sweep;
        submit(dsc);
    }
}

int ring_radius(Point from, Point to) {
    const auto length = std::hypot(to.x - from.x, to.y - from.y);
    return length <= short_trace_px ? 8 + int(std::ceil(length / 2)) : 0;
}

lv_area_t ring_area(Point from, Point to, int radius) {
    const int x = px((from.x + to.x) / 2), y = px((from.y + to.y) / 2);
    const int extent = radius + 1;
    return {x - extent, y - extent, x + extent, y + extent};
}

template<class Line, class Arc>
void paint_stroke(const lv_area_t& clip, Point from, Point to, uint32_t color, uint32_t outline,
                  bool verified, int radius, const Line& line, const Arc& arc) {
    const int width = verified ? 4 : 3;
    if (radius) {
        const Point center{(from.x + to.x) / 2, (from.y + to.y) / 2};
        trace_ring(center, radius + 1, width + 2, outline, verified, arc);
        trace_ring(center, radius, width - 1, color, verified, arc);
    } else {
        const int dash = verified ? 0 : 9;
        line_parts(clip, from, to, outline, width + 2, LV_OPA_COVER * 3 / 4, dash, line);
        line_parts(clip, from, to, color, width, LV_OPA_COVER, dash, line);
    }
}

bool draw_stroke(lv_layer_t* layer, Point from, Point to, const lv_area_t& bounds,
                 uint32_t color, uint32_t outline, lv_opa_t opacity, bool verified, int radius) {
    auto* stroke = lv_draw_layer_create(layer, LV_COLOR_FORMAT_ARGB8888, &bounds);
    if (!stroke) return false;
    paint_stroke(bounds, from, to, color, outline, verified, radius,
                 [&](const lv_draw_line_dsc_t& dsc) { lv_draw_line(stroke, &dsc); },
                 [&](const lv_draw_arc_dsc_t& dsc) { lv_draw_arc(stroke, &dsc); });
    lv_draw_image_dsc_t dsc;
    lv_draw_image_dsc_init(&dsc);
    dsc.src = stroke;
    dsc.opa = opacity;
    lv_draw_layer(layer, &dsc, &bounds);
    return true;
}

void blend_stroke_tile(lv_layer_t* layer, Point from, Point to, const lv_area_t& tile,
                       uint32_t color, uint32_t outline, lv_opa_t opacity, bool verified, int radius) {
    // The app task is the only caller. An unregistered software layer cannot
    // join the LVGL dispatch queue or wait for a heap allocation.
    constexpr auto argb = LV_COLOR_FORMAT_ARGB8888;
    alignas(LV_DRAW_BUF_ALIGN) static uint8_t storage[trace_scratch_bytes];
    lv_draw_buf_t buffer;
    const auto w = lv_area_get_width(&tile), h = lv_area_get_height(&tile);
    const auto stride = lv_draw_buf_width_to_stride(w, argb);
    if (lv_draw_buf_init(&buffer, w, h, argb, stride, storage, sizeof storage) != LV_RESULT_OK) return;
    std::memset(storage, 0, stride * h);
    lv_layer_t scratch{};
    scratch.draw_buf = &buffer;
    scratch.buf_area = tile;
    scratch.color_format = argb;
    lv_draw_task_t task{};
    task.target_layer = &scratch;
    task.clip_area = tile;
    task.opa = LV_OPA_COVER;
    paint_stroke(tile, from, to, color, outline, verified, radius,
                 [&](const lv_draw_line_dsc_t& dsc) { lv_draw_sw_line(&task, &dsc); },
                 [&](const lv_draw_arc_dsc_t& dsc) {
                     const int r = dsc.radius;
                     const lv_area_t area{dsc.center.x - r, dsc.center.y - r,
                                          dsc.center.x + r - 1, dsc.center.y + r - 1};
                     lv_draw_sw_arc(&task, &dsc, &area);
                 });
    lv_draw_sw_blend_dsc_t blend{};
    blend.blend_area = blend.src_area = &tile;
    blend.src_buf = storage;
    blend.src_stride = stride;
    blend.src_color_format = argb;
    blend.opa = opacity;
    task.target_layer = layer;
    lv_draw_sw_blend(&task, &blend);
}
} // namespace

bool line(lv_layer_t* layer, Point a, Point b, uint32_t color, int width, uint8_t opa, int dash) {
    return line_parts(layer->_clip_area, a, b, color, width, opa, dash,
                      [&](const lv_draw_line_dsc_t& dsc) { lv_draw_line(layer, &dsc); });
}

bool trace_ring_bounds(Point from, Point to, lv_area_t& bounds) {
    const int radius = ring_radius(from, to);
    if (!radius) return false;
    bounds = ring_area(from, to, radius);
    return true;
}

lv_opa_t trace_opacity(int64_t age) {
    const auto left = std::clamp(trace_lifetime_ms - age, int64_t{0}, trace_lifetime_ms);
    return static_cast<lv_opa_t>((LV_OPA_COVER * left + trace_lifetime_ms / 2) / trace_lifetime_ms);
}

bool draw_trace(lv_layer_t* layer, Point from, Point to, uint32_t color, uint32_t outline,
                lv_opa_t opacity, bool verified, bool tiled) {
    const int margin = verified ? 6 : 5;
    const int radius = ring_radius(from, to);
    lv_area_t bounds;
    if (radius) {
        bounds = ring_area(from, to, radius);
        if (bounds.x1 >= Viewport::width || bounds.x2 < 0 ||
            bounds.y1 >= Viewport::height || bounds.y2 < 0) return false;
    } else {
        if (!line_intersects(from, to, viewport, margin)) return false;
        bounds = {int(std::floor(std::min(from.x, to.x))) - margin,
                  int(std::floor(std::min(from.y, to.y))) - margin,
                  int(std::ceil(std::max(from.x, to.x))) + margin,
                  int(std::ceil(std::max(from.y, to.y))) + margin};
    }
    const auto& clip = layer->_clip_area;
    bounds = {std::max(bounds.x1, clip.x1), std::max(bounds.y1, clip.y1),
              std::min(bounds.x2, clip.x2), std::min(bounds.y2, clip.y2)};
    if (bounds.x1 > bounds.x2 || bounds.y1 > bounds.y2) return true;
    if (!tiled) return draw_stroke(layer, from, to, bounds, color, outline, opacity, verified, radius);

    if (!layer->draw_buf || layer->color_format != LV_COLOR_FORMAT_RGB565) return false;
    // Independent tiles have disjoint pixels. Apply opacity to the composited
    // stroke and casing as on Linux.
    for (int32_t y = bounds.y1; y <= bounds.y2; y += trace_tile_height) {
        for (int32_t x = bounds.x1; x <= bounds.x2; x += trace_tile_width) {
            const lv_area_t tile{x, y, std::min(bounds.x2, x + trace_tile_width - 1),
                                 std::min(bounds.y2, y + trace_tile_height - 1)};
            if (!radius && !line_intersects(from, to, tile, margin)) continue;
            blend_stroke_tile(layer, from, to, tile, color, outline, opacity, verified, radius);
        }
    }
    return true;
}

void draw_active_link(lv_layer_t* layer, Point from, Point to, Evidence evidence, int64_t age,
                      uint32_t color, uint32_t outline, uint32_t planned) {
    if (evidence == Evidence::Remaining) {
        const auto opacity = std::clamp(124 - int(age) * 124 / plan_lifetime, 0, 124);
        line(layer, from, to, planned, 1, static_cast<uint8_t>(opacity), 3);
        return;
    }
    const bool verified = evidence == Evidence::Verified;
    const int intensity = verified ? 252 : 220;
    const auto opacity = static_cast<uint8_t>(std::clamp(intensity * (line_lifetime - int(age)) /
                             (line_lifetime - flight_time), 0, intensity));
    const int dash = verified ? 0 : 9;
    line(layer, from, to, outline, verified ? 5 : 4, opacity, dash);
    line(layer, from, to, color, verified ? 3 : 2, opacity, dash);
}

Point pulse_position(Point from, Point to, int64_t age) {
    const double progress = double(age) / flight_time;
    return {from.x + (to.x - from.x) * progress, from.y + (to.y - from.y) * progress};
}

} // namespace meshmon::graphics
