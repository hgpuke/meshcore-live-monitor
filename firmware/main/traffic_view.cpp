#include "traffic_view.hpp"
#include "presentation/base_map.hpp"
#include "memory.hpp"

#include <algorithm>
#include <cmath>

using namespace meshmon;
using namespace meshmon::graphics;

namespace {
// Entries are expired every app tick, far inside the signed tick range.
int32_t age_at(int64_t now, uint32_t start) {
    return static_cast<int32_t>(static_cast<uint32_t>(now) - start);
}

int trail_lifetime(Evidence evidence) {
    return evidence == Evidence::Remaining ? plan_lifetime : flight_time + 40;
}

lv_area_t tile_area(size_t index) {
    constexpr int cols = Viewport::width / tile_width;
    const int x = int(index % cols) * tile_width;
    const int y = int(index / cols) * tile_height;
    return {x, y, x + tile_width - 1, y + tile_height - 1};
}

lv_area_t point_area(Point point, int radius) {
    const int x = std::lround(point.x), y = std::lround(point.y);
    return {x - radius, y - radius, x + radius, y + radius};
}

bool overlaps(const lv_area_t& a, const lv_area_t& b) {
    return a.x1 <= b.x2 && b.x1 <= a.x2 && a.y1 <= b.y2 && b.y1 <= a.y2;
}

template<class Stroke>
bool touches(const Stroke& stroke, const lv_area_t& area, bool trace) {
    lv_area_t ring;
    if (trace && trace_ring_bounds(stroke.a, stroke.b, ring)) return overlaps(area, ring);
    return line_intersects(stroke.a, stroke.b, area, 7);
}

template<class Array, class Filter, class Draw>
void draw_in_order(const Array& entries, int64_t now, Filter include, Draw draw) {
    std::array<const typename Array::value_type*, std::tuple_size_v<Array>> visible{};
    size_t count = 0;
    for (const auto& entry : entries) {
        if (entry.from && include(entry)) visible[count++] = &entry;
    }
    std::sort(visible.begin(), visible.begin() + count, [now](const auto* a, const auto* b) {
        if (a->evidence != b->evidence) return a->evidence < b->evidence;
        return age_at(now, a->start) > age_at(now, b->start);
    });
    for (size_t i = 0; i < count; ++i) draw(*visible[i]);
}

void dot(lv_layer_t* layer, Point point, int radius, uint32_t color) {
    const auto area = point_area(point, radius);
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_hex(color);
    dsc.radius = radius + 1;
    lv_draw_rect(layer, &dsc, &area);
}
} // namespace

void TrafficView::attach(lv_obj_t* object) {
    object_ = object;
    DIAG_LOG("Traffic slots: %zu traces, %zu animations, %zu B per entry, %zu B shared blend buffer",
             traces_.size(), trails_.size(), sizeof(Stroke), trace_scratch_bytes);
}

void TrafficView::detach() {
    object_ = nullptr;
    dirty_.reset();
    nav_cursor_ = cols * rows;
}

void TrafficView::damage(const lv_area_t& area) {
    if (!object_) return;
    for (size_t i = 0; i < dirty_.size(); ++i) {
        if (overlaps(area, tile_area(i))) dirty_.set(i);
    }
}

void TrafficView::damage(const Stroke& stroke, bool trace) {
    if (!object_ || !stroke.from) return;
    lv_area_t ring;
    if (trace && trace_ring_bounds(stroke.a, stroke.b, ring)) {
        damage(ring);
        return;
    }
    for (size_t i = 0; i < dirty_.size(); ++i) {
        if (line_intersects(stroke.a, stroke.b, tile_area(i), 7)) dirty_.set(i);
    }
}

void TrafficView::navigate(const Viewport& view, bool redraw) {
    const auto project = [&](auto& strokes) {
        for (auto& stroke : strokes) {
            const auto a = registry_.location(stroke.from), b = registry_.location(stroke.to);
            if (!a || !b) continue;
            stroke.a = CachedPoint::from(view.screen(web_mercator(*a)));
            stroke.b = CachedPoint::from(view.screen(web_mercator(*b)));
        }
    };
    project(traces_);
    project(trails_);
    dirty_.reset();
    nav_cursor_ = redraw ? 0 : cols * rows;
}

void TrafficView::damage_marker(Point point) { damage(point_area(point, 5)); }

void TrafficView::on_link(const Link& link, const Viewport& view, int64_t now) {
    const auto directed = [&](const Stroke& stroke) { return stroke.from == link.from && stroke.to == link.to; };
    const auto same = [&](const Stroke& stroke) { return stroke.event == link.event && directed(stroke); };
    auto trace = std::find_if(traces_.begin(), traces_.end(), [&](const Stroke& stroke) {
        return directed(stroke) || (stroke.from == link.to && stroke.to == link.from);
    });
    auto trail = std::find_if(trails_.begin(), trails_.end(), same);

    if (link.change == Change::Removed || link.evidence == Evidence::Remaining) {
        if (trace != traces_.end() && same(*trace)) {
            damage(*trace, true);
            *trace = {};
            DIAG_LOG("Trace withdrawn: route revised, event=%llu",
                     static_cast<unsigned long long>(link.event));
        }
    }
    if (link.change == Change::Removed) {
        if (trail != trails_.end()) {
            damage(*trail, false);
            *trail = {};
        }
        return;
    }
    const auto a = registry_.location(link.from), b = registry_.location(link.to);
    if (!a || !b) return;
    const auto from = web_mercator(*a), to = web_mercator(*b);
    const Stroke stroke{link.event, link.from, link.to, CachedPoint::from(view.screen(from)),
                        CachedPoint::from(view.screen(to)), static_cast<uint32_t>(now), link.evidence};
    if (link.evidence != Evidence::Remaining) {
        if (link.change == Change::Added || trace == traces_.end()) {
            if (trace == traces_.end()) {
                trace = std::find_if(traces_.begin(), traces_.end(), [&](const Stroke& slot) {
                    return !slot.from || age_at(now, slot.start) >= trace_lifetime_ms;
                });
            }
            if (trace == traces_.end()) {
                if (++trace_rejections_ == 1) {
                    ESP_LOGW(tag, "Trace rejected: %zu slots busy, event=%llu",
                             traces_.size(), static_cast<unsigned long long>(link.event));
                }
            } else {
                damage(*trace, true);
                *trace = stroke;
                damage(*trace, true);
            }
        } else if (same(*trace)) {
            trace->evidence = link.evidence;
            damage(*trace, true);
        }
    }
    if (link.change == Change::Added) {
        if (trail == trails_.end()) {
            trail = std::find_if(trails_.begin(), trails_.end(), [&](const Stroke& slot) {
                return !slot.from || age_at(now, slot.start) >= trail_lifetime(slot.evidence);
            });
        }
        if (trail == trails_.end()) {
            if (++animation_rejections_ == 1) {
                ESP_LOGW(tag, "Animation rejected: %zu slots busy, event=%llu",
                         trails_.size(), static_cast<unsigned long long>(link.event));
            }
        } else {
            damage(*trail, false);
            *trail = stroke;
            if (link.evidence != Evidence::Remaining) trail->start += std::min(int(link.order) * 67, 540);
        }
    } else if (trail != trails_.end()) {
        damage(*trail, false);
        trail->evidence = link.evidence;
    }
}

bool TrafficView::advance(int64_t now, size_t navigation_tile_rows) {
    for (auto& trace : traces_) {
        if (!trace.from) continue;
        const bool expired = age_at(now, trace.start) >= trace_lifetime_ms;
        if (expired || now / 1000 != now_ / 1000) damage(trace, true);
        if (expired) trace = {};
    }

    for (auto& trail : trails_) {
        if (!trail.from) continue;
        const auto age = age_at(now, trail.start);
        if (age < 0) continue;
        const auto previous = age_at(now_, trail.start);
        const bool expired = age >= trail_lifetime(trail.evidence);
        if (trail.evidence == Evidence::Remaining &&
            (expired || previous < 0 || now / 125 != now_ / 125)) damage(trail, false);
        if (trail.evidence != Evidence::Remaining && now / 40 != now_ / 40) {
            const auto prior_pulse = age_at(now_ / 40 * 40, trail.start);
            const auto next_pulse = age_at(now / 40 * 40, trail.start);
            if (prior_pulse >= 0 && prior_pulse <= flight_time) {
                damage(point_area(pulse_position(trail.a, trail.b, prior_pulse), 7));
            }
            if (next_pulse >= 0 && next_pulse <= flight_time) {
                damage(point_area(pulse_position(trail.a, trail.b, next_pulse), 7));
            }
        }
        if (expired) trail = {};
    }
    now_ = now;
    if (!object_) return false;

    if (navigating()) {
        // LVGL can split a band across both draw buffers and render the
        // second part while the first one is in flight.
        auto band = tile_area(nav_cursor_);
        const auto end = std::min(dirty_.size(), nav_cursor_ + cols * std::max<size_t>(1, navigation_tile_rows));
        band.x2 = Viewport::width - 1;
        band.y2 = tile_area(end - 1).y2;
        while (nav_cursor_ < end) dirty_.reset(nav_cursor_++);
        lv_obj_invalidate_area(object_, &band);
        return true;
    }

    int submitted = 0;
    for (size_t i = 0; dirty_.any() && i < dirty_.size() && submitted < 4; ++i) {
        cursor_ = (cursor_ + 1) % dirty_.size();
        if (!dirty_.test(cursor_)) continue;
        dirty_.reset(cursor_);
        const auto area = tile_area(cursor_);
        lv_obj_invalidate_area(object_, &area);
        ++submitted;
    }
    return submitted != 0;
}

void TrafficView::draw_links(lv_layer_t* layer, bool dark) const {
    const auto& clip = layer->_clip_area;
    bool buffer_ready = false;
    draw_in_order(traces_, now_, [&](const Stroke& stroke) { return touches(stroke, clip, true); },
        [&](const Stroke& stroke) {
            const auto opacity = trace_opacity(age_at(now_, stroke.start));
            if (opacity <= LV_OPA_MIN) return;
            if (!buffer_ready) {
                // Finish earlier commands (e.g. roads) before blending directly
                // into the same RGB565 band. Traces create no draw tasks.
                while (layer->draw_task_head) lv_draw_dispatch();
                buffer_ready = true;
            }
            draw_trace(layer, stroke.a, stroke.b, dark ? dark_packet : light_packet, dark ? dark_outline : light_outline, opacity,
                       stroke.evidence == Evidence::Verified, true);
        });
    // For observed links, the lasting stroke is visible from the start. Only
    // the moving pulse ends with the animation. Plans keep their neutral color.
    draw_in_order(trails_, now_, [&](const Stroke& stroke) {
        return stroke.evidence == Evidence::Remaining && age_at(now_, stroke.start) >= 0 && touches(stroke, clip, false);
    }, [&](const Stroke& stroke) {
        draw_active_link(layer, stroke.a, stroke.b, stroke.evidence, age_at(now_, stroke.start),
                         dark ? dark_packet : light_packet, dark ? dark_outline : light_outline,
                         dark ? dark_planned : light_planned);
    });
}

void TrafficView::draw_pulses(lv_layer_t* layer, bool dark) const {
    for (const auto& trail : trails_) {
        const auto age = age_at(now_ / 40 * 40, trail.start);
        if (!trail.from || trail.evidence == Evidence::Remaining || age < 0 || age > flight_time) continue;
        const auto point = pulse_position(trail.a, trail.b, age);
        if (!overlaps(point_area(point, 6), layer->_clip_area)) continue;
        dot(layer, point, 6, (dark ? dark_nodes : light_nodes).outline);
        dot(layer, point, 4, dark ? dark_packet : light_packet);
        dot(layer, point, 2, 0xffffff);
    }
}
