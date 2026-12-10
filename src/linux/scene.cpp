#include "scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

namespace meshmon {
namespace {
constexpr int W = Viewport::width;
constexpr int H = Viewport::height;
constexpr uint32_t water = 0x0c1c2b, land = 0x253437;
constexpr uint32_t panel = 0x101b25, border = 0x52636c;
constexpr uint32_t white = 0xf6f9fa, label = 0xd7e3e7, quiet = 0xa2b4be, ink = 0x0a1219;
constexpr int line_lifetime = 2700, plan_lifetime = 2100, flight_time = 610;
constexpr size_t max_trails = 128;

int px(double value) { return static_cast<int>(std::lround(value)); }

bool visible(Point a, int margin = 0) {
    return a.x >= -margin && a.x < W + margin && a.y >= -margin && a.y < H + margin;
}

template <size_t N>
bool visible(const std::array<Point, N>& group) {
    const auto outside = [&](auto test) { return std::all_of(group.begin(), group.end(), test); };
    return !outside([](Point p) { return p.x < -2; }) && !outside([](Point p) { return p.x > W + 2; }) &&
           !outside([](Point p) { return p.y < -2; }) && !outside([](Point p) { return p.y > H + 2; });
}

void rect(lv_layer_t* layer, int x, int y, int width, int height, uint32_t color,
          uint8_t opa = 255, int radius = 0, uint32_t outline = 0) {
    const lv_area_t area{x, y, x + width - 1, y + height - 1};
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_hex(color);
    dsc.bg_opa = opa;
    dsc.radius = radius;
    if (outline) {
        dsc.border_width = 1;
        dsc.border_color = lv_color_hex(outline);
    }
    lv_draw_rect(layer, &dsc, &area);
}

void dot(lv_layer_t* layer, Point p, int radius, uint32_t color, uint8_t opa = 255) {
    if (visible(p, radius)) {
        rect(layer, px(p.x) - radius, px(p.y) - radius, radius * 2 + 1, radius * 2 + 1, color, opa, radius + 1);
    }
}

void line(lv_layer_t* layer, Point a, Point b, uint32_t color, int width = 1,
          uint8_t opa = 255, int dash = 0) {
    if (!visible(std::array{a, b}) || opa < 3 || (a.x == b.x && a.y == b.y)) return;
    if (dash > 0) {
        const double length = std::hypot(b.x - a.x, b.y - a.y);
        if (length > 1200) return;
        for (double offset = 0; offset < length; offset += dash + 5) {
            const auto ease = [&](double distance) {
                return Point{a.x + (b.x - a.x) * distance / length, a.y + (b.y - a.y) * distance / length};
            };
            line(layer, ease(offset), ease(std::min(offset + dash, length)), color, width, opa);
        }
        return;
    }
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.p1 = {static_cast<float>(a.x), static_cast<float>(a.y)};
    dsc.p2 = {static_cast<float>(b.x), static_cast<float>(b.y)};
    dsc.color = lv_color_hex(color);
    dsc.width = width;
    dsc.opa = opa;
    dsc.round_start = dsc.round_end = width > 1;
    lv_draw_line(layer, &dsc);
}

void text(lv_layer_t* layer, const lv_font_t* font, int x, int y, int width,
          const char* value, uint32_t color, lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.font = font;
    dsc.color = lv_color_hex(color);
    dsc.align = align;
    dsc.text = value;
    dsc.text_local = true;
    const lv_area_t area{x, y, x + width - 1, y + font->line_height};
    lv_draw_label(layer, &dsc, &area);
}

void outlined_text(lv_layer_t* layer, const lv_font_t* font, const lv_area_t& area,
                   const char* value, uint32_t color) {
    const int width = lv_area_get_width(&area);
    for (const auto offset : {lv_point_t{-1, 0}, lv_point_t{1, 0}, lv_point_t{0, -1}, lv_point_t{0, 1}}) {
        text(layer, font, area.x1 + offset.x, area.y1 + offset.y, width, value, ink);
    }
    text(layer, font, area.x1, area.y1, width, value, color);
}

bool overlaps(const lv_area_t& a, const lv_area_t& b, int padding = 0) {
    return a.x1 <= b.x2 + padding && a.x2 + padding >= b.x1 &&
           a.y1 <= b.y2 + padding && a.y2 + padding >= b.y1;
}

void count_label(char* buffer, size_t size, uint64_t count, const char* label) {
    constexpr const char* units[] = {"", "k", "M", "G", "T", "P", "E"};
    size_t unit = 0;
    if (count > 9999) {
        do {
            count /= 1000;
            ++unit;
        } while (count >= 1000);
    }
    std::snprintf(buffer, size, "%llu%s %s", static_cast<unsigned long long>(count), units[unit], label);
}

uint32_t packet_color(uint8_t type) {
    switch (type) {
    case 4: return 0xffc575;
    case 5: case 6: return 0xa2a3ff;
    case 0: case 1: case 8: return 0x66eac6;
    case 2: return 0xeb9ab4;
    default: return 0x74caf4;
    }
}

lv_obj_t* panel_object(int y, int height) {
    auto* obj = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, W, height);
    lv_obj_set_pos(obj, 0, y);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}
} // namespace

Scene::Scene(const Registry& registry, const MapData& map)
    : registry_(registry), map_(map), map_object_(panel_object(0, H)), status_object_(panel_object(H, 32)) {
    constexpr auto regular = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    constexpr auto bold = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf";
    detail_font_ = lv_freetype_font_create(regular, LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 12,
                                           LV_FREETYPE_FONT_STYLE_NORMAL);
    place_font_ = lv_freetype_font_create(bold, LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 14,
                                          LV_FREETYPE_FONT_STYLE_NORMAL);
    main_font_ = lv_freetype_font_create(bold, LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 17,
                                         LV_FREETYPE_FONT_STYLE_NORMAL);
    lv_obj_add_event_cb(map_object_, [](lv_event_t* event) {
        static_cast<const Scene*>(lv_event_get_user_data(event))->draw_map(lv_event_get_layer(event));
    }, LV_EVENT_DRAW_MAIN, this);
    lv_obj_add_event_cb(status_object_, [](lv_event_t* event) {
        static_cast<const Scene*>(lv_event_get_user_data(event))->draw_status(lv_event_get_layer(event));
    }, LV_EVENT_DRAW_MAIN, this);
}

Scene::~Scene() {
    lv_obj_delete(map_object_);
    lv_obj_delete(status_object_);
    if (detail_font_) lv_freetype_font_delete(detail_font_);
    if (place_font_) lv_freetype_font_delete(place_font_);
    if (main_font_) lv_freetype_font_delete(main_font_);
}

void Scene::reset() {
    view_.reset();
    lv_obj_invalidate(map_object_);
}
void Scene::clear() {
    paths_.clear();
    selected_ = nullptr;
    lv_obj_invalidate(map_object_);
}
void Scene::pan(double x, double y) {
    view_.pan(x, y);
    lv_obj_invalidate(map_object_);
}
void Scene::zoom(double factor, Point anchor) {
    view_.zoom(factor, anchor);
    lv_obj_invalidate(map_object_);
}

void Scene::select(Point cursor) {
    selected_ = nullptr;
    double distance = 9;
    for (const auto& [key, node] : registry_.nodes()) {
        if (!node.location) continue;
        const auto p = view_.screen(web_mercator(*node.location));
        const double d = std::hypot(cursor.x - p.x, cursor.y - p.y);
        if (d < distance) {
            distance = d;
            selected_ = &node;
        }
    }
    lv_obj_invalidate(map_object_);
}

void Scene::on_link(const Link& link, int64_t now_ms) {
    const auto active = std::find_if(paths_.begin(), paths_.end(), [&](const Trail& item) {
        return item.link.event == link.event && item.link.from == link.from && item.link.to == link.to;
    });
    if (link.change == Change::Removed) {
        if (active != paths_.end()) {
            paths_.erase(active);
            lv_obj_invalidate(map_object_);
        }
        return;
    }
    if (active != paths_.end() && link.change == Change::Updated) {
        active->link.evidence = link.evidence;
    } else if (link.change == Change::Added) {
        if (active != paths_.end()) paths_.erase(active);
        if (paths_.size() == max_trails) paths_.pop_front();
        const int delay = link.evidence == Evidence::Remaining ? 0 : std::min(int(link.order) * 67, 540);
        paths_.push_back({link, now_ms + delay});
    }
    lv_obj_invalidate(map_object_);
}

void Scene::frame(int64_t now_ms, SourceState state, bool live, const TrafficStats& stats) {
    time_ms_ = now_ms;
    const bool animated = !paths_.empty();
    paths_.erase(std::remove_if(paths_.begin(), paths_.end(), [&](const Trail& trail) {
        const auto duration = trail.link.evidence == Evidence::Remaining ? plan_lifetime : line_lifetime;
        return time_ms_ - trail.start_ms >= duration;
    }), paths_.end());
    if (animated || revision_ != registry_.revision()) lv_obj_invalidate(map_object_);
    revision_ = registry_.revision();
    if (state_ != state || live_ != live || stats_.reports != stats.reports || stats_.events != stats.events) {
        state_ = state;
        live_ = live;
        stats_ = stats;
        lv_obj_invalidate(status_object_);
    }
}

Point Scene::point(MapPoint p) const {
    return view_.screen({double(map_.west + p.x), double(map_.north + p.y)});
}

void Scene::draw_map(lv_layer_t* layer) const {
    const auto* detail = detail_font_ ? detail_font_ : LV_FONT_DEFAULT;
    const auto* place_text = place_font_ ? place_font_ : LV_FONT_DEFAULT;
    const auto* main = main_font_ ? main_font_ : LV_FONT_DEFAULT;
    rect(layer, 0, 0, W, H, water);
    constexpr uint32_t fills[] = {land, water, land};
    for (size_t level = 0; level < map_.fill.size(); ++level) {
        for (const auto& shape : map_.fill[level]) {
            std::array pts{point(shape[0]), point(shape[1]), point(shape[2])};
            if (!visible(pts)) continue;
            lv_draw_triangle_dsc_t dsc;
            lv_draw_triangle_dsc_init(&dsc);
            dsc.color = lv_color_hex(fills[level]);
            for (size_t i = 0; i < pts.size(); ++i) {
                pts[i] = {double(px(pts[i].x)), double(px(pts[i].y))};
                dsc.p[i] = {static_cast<float>(pts[i].x), static_cast<float>(pts[i].y)};
            }
            lv_draw_triangle(layer, &dsc);
            // Join neighboring triangles on the same pixel grid as the fill.
            for (size_t i = 0; i < pts.size(); ++i) {
                line(layer, pts[i], pts[(i + 1) % pts.size()], fills[level], 3);
            }
        }
    }

    const bool zoomed = view_.scale() >= 0.1;
    if (zoomed) {
        for (const auto& road : map_.roads[0]) line(layer, point(road[0]), point(road[1]), 0x344347);
    }
    for (const auto& road : map_.roads[1]) line(layer, point(road[0]), point(road[1]), 0x485857);

    struct Pulse { Point position; uint32_t color; };
    std::array<Pulse, max_trails> pulses{};
    size_t pulse_count = 0;
    for (const auto kind : {Evidence::Remaining, Evidence::Inferred, Evidence::Verified}) {
        for (const auto& trail : paths_) {
            if (trail.link.evidence != kind) continue;
            const auto age = time_ms_ - trail.start_ms;
            if (age < 0 || !trail.link.from->location || !trail.link.to->location) continue;
            const auto p1 = view_.screen(web_mercator(*trail.link.from->location));
            const auto p2 = view_.screen(web_mercator(*trail.link.to->location));
            if (kind == Evidence::Remaining) {
                const auto opacity = std::clamp(124 - int(age) * 124 / plan_lifetime, 0, 124);
                line(layer, p1, p2, 0xafc2d7, 1, static_cast<uint8_t>(opacity), 3);
                continue;
            }

            const auto color = packet_color(trail.link.type);
            const bool verified = kind == Evidence::Verified;
            const int intensity = verified ? 252 : 220;
            const auto opacity = static_cast<uint8_t>(std::clamp(intensity * (line_lifetime - int(age)) /
                                (line_lifetime - flight_time), 0, intensity));
            const int dash = verified ? 0 : 9;
            line(layer, p1, p2, ink, verified ? 5 : 4, opacity, dash);
            line(layer, p1, p2, color, verified ? 3 : 2, opacity, dash);
            if (age <= flight_time) {
                const double move = double(age) / flight_time;
                pulses[pulse_count++] = {{p1.x + (p2.x - p1.x) * move, p1.y + (p2.y - p1.y) * move}, color};
            }
        }
    }

    std::array<lv_area_t, Registry::capacity> markers{};
    size_t marker_count = 0;
    for (const auto& [key, node] : registry_.nodes()) {
        if (!node.location) continue;
        const auto p = view_.screen(web_mercator(*node.location));
        if (!visible(p, 5)) continue;
        const bool relay = node.role == Role::Repeater || node.role == Role::Room;
        const int radius = relay ? 4 : 3;
        dot(layer, p, radius, ink);
        dot(layer, p, radius - 1, relay ? 0xb9eddd : 0x9eb5c5);
        if (relay) dot(layer, p, 1, ink);
        markers[marker_count++] = {px(p.x) - radius, px(p.y) - radius, px(p.x) + radius, px(p.y) + radius};
    }
    for (size_t i = 0; i < pulse_count; ++i) {
        const auto& pulse = pulses[i];
        dot(layer, pulse.position, 6, ink);
        dot(layer, pulse.position, 4, pulse.color);
        dot(layer, pulse.position, 2, 0xffffff);
    }

    const double units = 5000 / (40075016.686 * std::cos(58.42 * 3.14159265358979323846 / 180) / (1 << 20));
    const int scale_width = std::max(1, px(units * view_.scale()));
    const int scale_right = 9 + scale_width;
    constexpr lv_area_t controls{446, 8, 471, 81};
    constexpr lv_area_t attribution{365, 270, 472, H - 1};
    constexpr lv_area_t selection{59, 246, 420, 272};
    std::array<lv_area_t, 64> placed{};
    size_t placed_count = 0;
    placed[placed_count++] = controls;
    placed[placed_count++] = {7, 266, std::max(50, scale_right), H - 1};
    placed[placed_count++] = attribution;
    if (selected_ && selected_->location) placed[placed_count++] = selection;

    for (const auto& place : map_.places) {
        if (place.tier >= 3 || (place.tier == 2 && !zoomed)) continue;
        const auto p = point(place.point);
        if (!visible(p)) continue;
        const auto* font = place.tier == 0 ? main : place_text;
        lv_point_t size{};
        lv_text_get_size(&size, place.name.c_str(), font, 0, 0, W, LV_TEXT_FLAG_EXPAND);
        const int width = size.x + 2;
        const int height = font->line_height;
        const int x = px(p.x), y = px(p.y);
        constexpr int gap = 8;
        const lv_point_t positions[]{
            {x + gap, y - height / 2}, {x - width - gap, y - height / 2},
            {x - width / 2, y + gap}, {x - width / 2, y - height - gap},
            {x - width / 2, y + gap + 6}, {x - width / 2, y - height - gap - 6},
        };
        std::optional<lv_area_t> best;
        auto fewest = marker_count + 1;
        for (const auto pos : positions) {
            const lv_area_t area{pos.x, pos.y, pos.x + width - 1, pos.y + height - 1};
            if (area.x1 < 4 || area.x2 >= W - 4 || area.y1 < 4 || area.y2 >= H - 4) continue;
            if (std::any_of(placed.begin(), placed.begin() + placed_count,
                            [&](const auto& other) { return overlaps(area, other, 3); })) continue;
            const auto count = static_cast<size_t>(std::count_if(
                markers.begin(), markers.begin() + marker_count,
                [&](const auto& marker) { return overlaps(area, marker, 2); }));
            if (count < fewest) {
                best = area;
                fewest = count;
                if (fewest == 0) break;
            }
        }
        if (!best || placed_count == placed.size()) continue;
        placed[placed_count++] = *best;
        const lv_area_t origin{x, y, x, y};
        if (std::none_of(markers.begin(), markers.begin() + marker_count,
                         [&](const auto& marker) { return overlaps(origin, marker, 2); })) {
            dot(layer, p, 1, quiet);
        }
        outlined_text(layer, font, *best, place.name.c_str(), place.tier == 0 ? white : label);
    }

    rect(layer, controls.x1, controls.y1, lv_area_get_width(&controls), lv_area_get_height(&controls),
         panel, 255, 5, border);
    line(layer, {447, 32}, {470, 32}, border);
    line(layer, {447, 57}, {470, 57}, border);
    line(layer, {453, 20}, {465, 20}, white, 3);
    line(layer, {459, 14}, {459, 26}, white, 3);
    line(layer, {453, 44}, {465, 44}, white, 3);
    rect(layer, 453, 63, 13, 13, panel, 255, 2, white);
    dot(layer, {459, 69}, 1, white);

    line(layer, {9, 269}, {double(scale_right), 269}, quiet);
    line(layer, {9, 266}, {9, 270}, quiet);
    line(layer, {double(scale_right), 266}, {double(scale_right), 270}, quiet);
    text(layer, detail, 9, 272, 42, "5 km", label);
    text(layer, detail, attribution.x1, 272, lv_area_get_width(&attribution), "Natural Earth",
         quiet, LV_TEXT_ALIGN_RIGHT);

    if (selected_ && selected_->location) {
        const auto p = view_.screen(web_mercator(*selected_->location));
        dot(layer, p, 6, ink);
        dot(layer, p, 5, white);
        dot(layer, p, 2, 0x406d63);
        const auto name = selected_->name.empty() ? selected_->key.substr(0, 12) : selected_->name;
        rect(layer, selection.x1, selection.y1, lv_area_get_width(&selection), lv_area_get_height(&selection),
             panel, 255, 4, border);
        text(layer, place_text, selection.x1 + 6, selection.y1 + 4, lv_area_get_width(&selection) - 12,
             name.c_str(), white, LV_TEXT_ALIGN_CENTER);
    }
}

void Scene::draw_status(lv_layer_t* layer) const {
    const auto* font = main_font_ ? main_font_ : LV_FONT_DEFAULT;
    const int y = H + (32 - font->line_height) / 2;
    rect(layer, 0, H, W, 32, panel);
    rect(layer, 0, H, W, 1, border);
    rect(layer, 3, H + 3, 71, 26, live_ ? 0x1d4e41 : 0x314d67, 255, 4);

    const auto field = [&](int left, int right, const char* value, uint32_t color) {
        text(layer, font, left, y, right - left, value, color, LV_TEXT_ALIGN_CENTER);
    };
    field(4, 73, live_ ? "Live" : "Replay", white);
    for (const int divider : {198, 246, 364}) rect(layer, divider, H + 5, 1, 22, border);

    const char* status = "MQTT av";
    uint32_t status_color = label;
    switch (state_) {
    case SourceState::Finished: status = "Slut"; break;
    case SourceState::Connecting: status = "MQTT …"; status_color = 0xffd385; break;
    case SourceState::Subscribed: status = "MQTT OK"; status_color = 0x94f0c4; break;
    case SourceState::Disconnected: status = "MQTT nere"; status_color = 0xffb4a9; break;
    case SourceState::Error: status = live_ ? "MQTT fel" : "Filfel"; status_color = 0xffb4a9; break;
    default: break;
    }
    field(77, 198, status, status_color);
    field(199, 246, "LPI", label);

    char reports[32], events[32];
    count_label(reports, sizeof reports, stats_.reports, "rapp");
    count_label(events, sizeof events, stats_.events, "händ");
    field(247, 364, reports, white);
    field(365, W, events, white);
}
} // namespace meshmon
