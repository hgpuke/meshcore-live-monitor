#include "scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace meshmon {
namespace {
constexpr int W = Viewport::width;
constexpr int H = Viewport::height;
constexpr uint32_t sea = 0x0b1c2a, land = 0x1a292b, water = 0x0a2637;
constexpr uint32_t panel = 0x0c1720, border = 0x2a414b;
constexpr uint32_t white = 0xe7eff1, label = 0x9daeb4, quiet = 0x6e8791;
constexpr int line_lifetime = 2700, plan_lifetime = 2100, flight_time = 610;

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
          uint8_t opa = 255, bool dashed = false) {
    if (!visible(std::array{a, b}) || opa < 3 || (a.x == b.x && a.y == b.y)) return;
    if (dashed) {
        const double length = std::hypot(b.x - a.x, b.y - a.y);
        if (length > 1200) return;
        for (double offset = 0; offset < length; offset += 7) {
            const auto ease = [&](double distance) {
                return Point{a.x + (b.x - a.x) * distance / length, a.y + (b.y - a.y) * distance / length};
            };
            line(layer, ease(offset), ease(std::min(offset + 4, length)), color, width, opa);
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
    constexpr auto font_path = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    small_font_ = lv_freetype_font_create(font_path, LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 10,
                                          LV_FREETYPE_FONT_STYLE_NORMAL);
    main_font_ = lv_freetype_font_create(font_path, LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 12,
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
    if (small_font_) lv_freetype_font_delete(small_font_);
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
        if (paths_.size() == 128) paths_.pop_front();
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
    const auto* small = small_font_ ? small_font_ : LV_FONT_DEFAULT;
    const auto* main = main_font_ ? main_font_ : LV_FONT_DEFAULT;
    rect(layer, 0, 0, W, H, sea);
    const uint32_t fills[] = {land, water, land};
    for (size_t level = 0; level < map_.fill.size(); ++level) {
        for (const auto& shape : map_.fill[level]) {
            const std::array pts{point(shape[0]), point(shape[1]), point(shape[2])};
            if (!visible(pts)) continue;
            lv_draw_triangle_dsc_t dsc;
            lv_draw_triangle_dsc_init(&dsc);
            dsc.color = lv_color_hex(fills[level]);
            for (size_t i = 0; i < pts.size(); ++i) {
                dsc.p[i] = {static_cast<float>(pts[i].x), static_cast<float>(pts[i].y)};
            }
            lv_draw_triangle(layer, &dsc);
        }
        // Cover the anti-aliased edges shared by adjacent triangles.
        for (const auto& shape : map_.fill[level]) {
            for (size_t i = 0; i < shape.size(); ++i) {
                line(layer, point(shape[i]), point(shape[(i + 1) % shape.size()]), fills[level], 2);
            }
        }
    }
    for (const auto& road : map_.roads[0]) line(layer, point(road[0]), point(road[1]), 0x354748);
    for (const auto& road : map_.roads[1]) line(layer, point(road[0]), point(road[1]), 0x56605a);

    std::array<lv_area_t, 64> placed{};
    size_t placed_count = 0;
    for (const auto& place : map_.places) {
        if (place.tier == 2 && view_.scale() <= 0.075) continue;
        const auto p = point(place.point);
        if (!visible(p)) continue;
        const int x = px(p.x) + 4, y = px(p.y) - 13;
        const int width = static_cast<int>(place.name.size()) * 6 + 4;
        const lv_area_t bounds{x - 3, y - 1, x + width - 1, y + 13};
        const auto overlaps = [&](const lv_area_t& other) {
            return bounds.x1 <= other.x2 && bounds.x2 >= other.x1 && bounds.y1 <= other.y2 && bounds.y2 >= other.y1;
        };
        if (placed_count == placed.size() || std::any_of(placed.begin(), placed.begin() + placed_count, overlaps)) continue;
        placed[placed_count++] = bounds;
        if (place.tier != 3) dot(layer, p, 1, 0x6c807e);
        text(layer, place.tier == 0 ? main : small, x, y, width, place.name.c_str(),
             place.tier == 3 ? 0x627f94 : place.tier == 0 ? 0xb9c9cc : 0x8caaab);
    }

    for (const auto& trail : paths_) {
        const auto age = time_ms_ - trail.start_ms;
        if (age < 0 || !trail.link.from->location || !trail.link.to->location) continue;
        const auto p1 = view_.screen(web_mercator(*trail.link.from->location));
        const auto p2 = view_.screen(web_mercator(*trail.link.to->location));
        const auto color = packet_color(trail.link.type);
        const auto kind = trail.link.evidence;
        if (kind == Evidence::Remaining) {
            const auto opacity = std::clamp(110 - int(age) * 110 / plan_lifetime, 0, 110);
            line(layer, p1, p2, 0xa4a8cc, 1, static_cast<uint8_t>(opacity), true);
            continue;
        }

        const bool verified = kind == Evidence::Verified;
        const int intensity = verified ? 245 : 170;
        const auto opacity = static_cast<uint8_t>(std::clamp(intensity * (line_lifetime - int(age)) /
                            (line_lifetime - flight_time), 0, intensity));
        if (verified) line(layer, p1, p2, color, 5, opacity / 8);
        line(layer, p1, p2, color, verified ? 2 : 1, opacity);
        if (age <= flight_time) {
            const double move = double(age) / flight_time;
            const Point pulse{p1.x + (p2.x - p1.x) * move, p1.y + (p2.y - p1.y) * move};
            dot(layer, pulse, 5, color, 45);
            dot(layer, pulse, 3, color);
            dot(layer, pulse, 1, 0xffffff);
        }
    }

    for (const auto& [key, node] : registry_.nodes()) {
        if (!node.location) continue;
        const auto p = view_.screen(web_mercator(*node.location));
        if (!visible(p, 5)) continue;
        const bool relay = node.role == Role::Repeater || node.role == Role::Room;
        dot(layer, p, relay ? 3 : 2, 0x112327);
        dot(layer, p, relay ? 2 : 1, relay ? 0x8cc6b3 : 0x6b93a5);
    }

    rect(layer, 8, 8, 199, 21, panel, 236, 4, border);
    line(layer, {15, 18}, {27, 18}, 0x66eac6, 2);
    text(layer, small, 31, 11, 51, "Verifierad", label);
    line(layer, {85, 18}, {97, 18}, 0x66eac6, 1, 168);
    text(layer, small, 101, 11, 45, "Härledd", label);
    line(layer, {150, 18}, {162, 18}, 0xa4a8cc, 1, 180, true);
    text(layer, small, 166, 11, 35, "Kvar", label);

    rect(layer, 446, 8, 26, 74, panel, 245, 5, border);
    line(layer, {447, 32}, {470, 32}, border);
    line(layer, {447, 57}, {470, 57}, border);
    line(layer, {454, 20}, {464, 20}, white, 2);
    line(layer, {459, 15}, {459, 25}, white, 2);
    line(layer, {454, 44}, {464, 44}, white, 2);
    rect(layer, 455, 65, 8, 8, panel, 255, 0, label);
    dot(layer, {459, 69}, 1, white);

    const double units = 5000 / (40075016.686 * std::cos(58.42 * 3.14159265358979323846 / 180) / (1 << 20));
    const int scale_width = std::max(1, px(units * view_.scale()));
    line(layer, {9, 272}, {double(9 + scale_width), 272}, 0x798e92);
    line(layer, {9, 269}, {9, 273}, 0x798e92);
    line(layer, {double(9 + scale_width), 269}, {double(9 + scale_width), 273}, 0x798e92);
    text(layer, small, 9, 274, 47, "5 km", label);
    text(layer, small, 315, 274, 157, "Natural Earth",
         quiet, LV_TEXT_ALIGN_RIGHT);

    if (selected_ && selected_->location) {
        const auto p = view_.screen(web_mercator(*selected_->location));
        dot(layer, p, 4, 0xe0f3f5);
        dot(layer, p, 2, 0x406d63);
        const auto name = selected_->name.empty() ? selected_->key.substr(0, 12) : selected_->name;
        rect(layer, 101, 248, 278, 22, panel, 246, 4, border);
        text(layer, main, 106, 250, 268, name.c_str(), white, LV_TEXT_ALIGN_CENTER);
    }
}

void Scene::draw_status(lv_layer_t* layer) const {
    const auto* small = small_font_ ? small_font_ : LV_FONT_DEFAULT;
    const auto* main = main_font_ ? main_font_ : LV_FONT_DEFAULT;
    rect(layer, 0, H, W, 32, panel);
    rect(layer, 0, H, W, 1, border);
    rect(layer, 8, H + 6, 67, 20, live_ ? 0x193931 : 0x253043, 255, 4);
    text(layer, main, 9, H + 8, 66, live_ ? "Live" : "Replay", white, LV_TEXT_ALIGN_CENTER);
    text(layer, main, 86, H + 8, 32, "LPI", label);
    uint32_t status_color = quiet;
    const char* status = "MQTT av";
    switch (state_) {
    case SourceState::Finished: status = "MQTT av · Slut"; break;
    case SourceState::Connecting: status = "MQTT ansluter"; status_color = 0xe2bc6f; break;
    case SourceState::Subscribed: status = "MQTT ansluten"; status_color = 0x8ae6b7; break;
    case SourceState::Disconnected: status = "MQTT frånkopplad"; status_color = 0xf29588; break;
    case SourceState::Error: status = live_ ? "MQTT fel" : "Replay fel"; status_color = 0xf29588; break;
    default: break;
    }
    dot(layer, {125, H + 16}, 3, status_color);
    text(layer, small, 133, H + 10, 112, status, label);
    rect(layer, 244, H + 6, 1, 20, border);
    rect(layer, 363, H + 6, 1, 20, border);
    char reports[48], events[48];
    std::snprintf(reports, sizeof reports, "Rapporter  %llu", static_cast<unsigned long long>(stats_.reports));
    std::snprintf(events, sizeof events, "Händelser  %llu", static_cast<unsigned long long>(stats_.events));
    text(layer, main, 252, H + 8, 110, reports, white);
    text(layer, main, 372, H + 8, 108, events, white);
}
} // namespace meshmon
