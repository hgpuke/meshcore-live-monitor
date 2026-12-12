#include "monitor_views.hpp"
#include "history.hpp"
#include "ui_widgets.hpp"
#include "memory.hpp"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <numeric>

namespace monitor_ui {
namespace {
constexpr int W = meshmon::Viewport::width;
constexpr auto views = std::array{View::Map, View::Chat, View::Packets, View::Stats};
constexpr const char* names[] = {"Karta", "Public Chat", "Paketmonitor", "Statistik"};
constexpr const char* types[] = {"REQ", "RESPONSE", "TXT", "ACK", "ADVERT", "GRP TXT", "GRP DATA", "ANON REQ",
                                "PATH", "TRACE", "MULTIPART", "CONTROL", "12", "13", "14", "RAW"};
constexpr const char* filter_items = "Alla typer\nREQ\nRESPONSE\nTXT\nACK\nADVERT\nGRP TXT\nGRP DATA\nANON REQ\nPATH\nTRACE\nMULTIPART\nCONTROL\n12\n13\n14\nRAW";
constexpr const char* routes[] = {"Transport Flood", "Flood", "Direct", "Transport Direct"};
constexpr const char* directions[] = {"?", "RX", "TX"};
constexpr size_t page_rows = 4;
enum class Content { List, Detail, Raw };
View current;
lv_obj_t* root = nullptr;
lv_obj_t* menu = nullptr;
lv_obj_t* menu_button = nullptr;
lv_obj_t* content = nullptr;
lv_obj_t* body = nullptr;
lv_obj_t* older_button = nullptr;
lv_obj_t* newer_button = nullptr;
lv_obj_t* mode_button = nullptr;
std::array<lv_obj_t*, page_rows> row_buttons{};
std::array<uint32_t, page_rows> rows{};
std::array<uint32_t, page_rows> matches{};
std::array<lv_obj_t*, 2> charts{};
Select navigate_to = nullptr;
const meshmon::MonitorStats* chart_stats = nullptr;
uint32_t cursor = 0, selected = 0, seen_end = 0;
size_t found = 0, shown = 0;
int filter = -1;
int64_t last_update = 0;
Content page = Content::List, target = Content::List;
bool older = true, scanning = false, live_page = true, events_only = false, stats_detail = false, rebuild_stats = false;

void color_text(lv_obj_t* label) { lv_obj_set_style_text_color(label, lv_color_hex(ui_palette().text), 0); }

lv_obj_t* label_at(lv_obj_t* parent, const char* text, int x, int y, int width, const lv_font_t* font = &map_text_14) {
    auto* label = lv_label_create(parent);
    lv_obj_set_width(label, width);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_style_text_font(label, font, 0);
    color_text(label);
    lv_label_set_text_static(label, text);
    return label;
}

lv_obj_t* control(lv_obj_t* parent, const char* text, int x, int y, int width, lv_event_cb_t action) {
    auto* button = button_with_label(parent, width, 34, text);
    lv_obj_set_pos(button, x, y);
    lv_obj_add_event_cb(button, action, LV_EVENT_CLICKED, nullptr);
    return button;
}

void enabled(lv_obj_t* button, bool enable) {
    if (enable) lv_obj_remove_state(button, LV_STATE_DISABLED);
    else lv_obj_add_state(button, LV_STATE_DISABLED);
    lv_obj_set_style_opa(button, LV_OPA_50, LV_STATE_DISABLED);
}

void close_menu() {
    if (!menu) return;
    auto* old = menu;
    menu = nullptr;
    lv_obj_delete(old);
}

void hex(char* dest, const uint8_t* bytes, size_t count) {
    constexpr char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < count; ++i) {
        *dest++ = digits[bytes[i] >> 4];
        *dest++ = digits[bytes[i] & 15];
    }
    *dest = '\0';
}

// Keep bounded label fields on UTF-8 boundaries and on one screen line.
void name_to(char* text, size_t size, std::string_view name) {
    auto len = std::min(size - 1, name.size());
    while (len < name.size() && len && (static_cast<uint8_t>(name[len]) & 0xc0) == 0x80) --len;
    for (size_t i = 0; i < len; ++i) text[i] = static_cast<uint8_t>(name[i]) < ' ' ? ' ' : name[i];
    text[len] = '\0';
}

void station(char* text, size_t size, const meshmon::Registry& registry, const uint8_t* key, size_t bytes) {
    if (!bytes || bytes > 32) { name_to(text, size, "okänd"); return; }
    char id[65];
    hex(id, key, bytes);
    if (bytes == 32) {
        if (const auto* node = registry.get(id); node && !node->name.empty()) name_to(text, size, node->name);
        else std::snprintf(text, size, "%.12s", id);
    } else std::snprintf(text, size, "%s (prefix)", id);
}

void timestamp(char (&out)[28], uint32_t utc, bool full) {
    const auto time = static_cast<std::time_t>(utc);
    std::tm split{};
    if (!utc || !gmtime_r(&time, &split)) { std::strcpy(out, "Okänd tid"); return; }
    std::strftime(out, sizeof out, full ? "%Y-%m-%d %H:%M:%S UTC" : "%H:%M:%S", &split);
}

void scan_from(uint32_t from, bool descending, bool latest = false) {
    cursor = from;
    older = descending;
    live_page = latest;
    found = 0;
    scanning = true;
    if (!shown) lv_label_set_text_static(body, "Söker i historiken");
}

void newest() {
    const auto end = current == View::Chat ? history::chat_end() : history::packet_end();
    seen_end = end;
    scan_from(end - 1, true, true);
}

void change_selection() {
    shown = 0;
    for (auto* button : row_buttons) lv_obj_add_flag(button, LV_OBJ_FLAG_HIDDEN);
    newest();
}

void older_click(lv_event_t*) { if (!scanning && shown) scan_from(rows[shown - 1] - 1, true); }
void newer_click(lv_event_t*) { if (!scanning && shown) scan_from(rows[0] + 1, false); }

void make_list(bool resume = false) {
    if (!resume) shown = 0;
    older_button = control(content, "Äldre", 12, 232, 104, older_click);
    newer_button = control(content, "Nyare", 125, 232, 104, newer_click);
    control(content, "Senaste", 364, 232, 104, [](lv_event_t*) { newest(); });
    body = label_at(content, "", 12, 12, 456);
    if (current == View::Chat) {
        // Bounded page with full messages. Drag to scroll long UTF-8 text.
        lv_obj_set_height(body, LV_SIZE_CONTENT);
        auto* scroll = lv_obj_create(content);
        lv_obj_remove_style_all(scroll);
        lv_obj_set_pos(scroll, 12, 40);
        lv_obj_set_size(scroll, 456, 185);
        lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
        lv_obj_set_parent(body, scroll);
        lv_obj_set_pos(body, 0, 0);
        label_at(content, "Uppgivna avsändarnamn · UTC", 12, 10, 456, &map_text);
    } else {
        lv_obj_set_pos(body, 12, 52);
        auto* list = lv_dropdown_create(content);
        lv_obj_set_size(list, 180, 34);
        lv_obj_set_pos(list, 12, 6);
        lv_obj_set_style_text_font(list, &map_text_14, 0);
        lv_obj_set_style_bg_color(list, lv_color_hex(ui_palette().panel), 0);
        color_text(list);
        lv_dropdown_set_symbol(list, "v");
        lv_dropdown_set_options_static(list, filter_items);
        lv_dropdown_set_selected(list, filter + 1);
        auto* options = lv_dropdown_get_list(list);
        lv_obj_set_style_bg_color(options, lv_color_hex(ui_palette().panel), 0);
        lv_obj_set_style_bg_color(options, lv_color_hex(ui_palette().pressed), LV_PART_SELECTED);
        lv_obj_set_style_text_color(options, lv_color_hex(ui_palette().text), LV_PART_SELECTED);
        lv_obj_set_style_text_font(options, &map_text_14, 0);
        color_text(options);
        lv_obj_add_event_cb(list, [](lv_event_t* e) {
            filter = int(lv_dropdown_get_selected(lv_event_get_target_obj(e))) - 1;
            change_selection();
        }, LV_EVENT_VALUE_CHANGED, nullptr);
        mode_button = control(content, events_only ? "Händelser" : "Observationer", 205, 6, 160, [](lv_event_t*) {
            events_only = !events_only;
            lv_label_set_text_static(lv_obj_get_child(mode_button, 0), events_only ? "Händelser" : "Observationer");
            change_selection();
        });
        label_at(content, "UTC", 415, 14, 50, &map_text);
        for (size_t i = 0; i < row_buttons.size(); ++i) {
            auto* button = button_with_label(content, 456, 37, "");
            lv_obj_set_pos(button, 12, 47 + i * 44);
            auto* text = lv_obj_get_child(button, 0);
            lv_obj_set_width(text, 432);
            lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_LEFT, 0);
            lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
            lv_obj_add_flag(button, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_event_cb(button, [](lv_event_t* e) {
                const auto index = reinterpret_cast<uintptr_t>(lv_event_get_user_data(e));
                if (!scanning && index < shown) { selected = rows[index]; target = Content::Detail; }
            }, LV_EVENT_CLICKED, reinterpret_cast<void*>(i));
            row_buttons[i] = button;
        }
    }
    enabled(older_button, false);
    enabled(newer_button, false);
    if (!resume) newest();
}

void draw_list(const meshmon::Registry& registry, uint32_t begin, uint32_t end) {
    enabled(older_button, shown && rows[shown - 1] > begin);
    enabled(newer_button, shown && rows[0] + 1 < end);
    if (!shown) lv_label_set_text_static(body, history::available() ? "Ingen historik för urvalet" : "SD-kort saknas");
    else if (current == View::Packets) lv_label_set_text_static(body, "");
    if (current == View::Chat && shown) {
        char text[560]{};
        auto scroll = lv_obj_get_parent(body);
        size_t used = 0;
        for (size_t i = 0; i < shown; ++i) {
            history::ChatRow row{};
            if (!history::chat(rows[i], row)) continue;
            row.message.text.back() = 0;
            const std::string_view full(row.message.text.data());
            const auto delim = full.find(": ");
            char sender[80], date[28];
            name_to(sender, sizeof sender, delim == full.npos || delim == 0 ? "Okänd avsändare" : full.substr(0, delim));
            timestamp(date, row.message.sent_at, true);
            auto message = delim == full.npos ? full : full.substr(delim + 2);
            const int n = std::snprintf(text + used, sizeof text - used, "%s%s · %s\n%.*s",
                                        i ? "\n\n" : "", sender, date, int(message.size()), message.data());
            if (n < 0 || size_t(n) >= sizeof text - used) break;
            used += n;
        }
        if (std::strcmp(lv_label_get_text(body), text)) {
            lv_label_set_text(body, text);
            lv_obj_scroll_to_y(scroll, 0, LV_ANIM_OFF);
        }
    } else if (current == View::Packets) {
        for (size_t i = 0; i < row_buttons.size(); ++i) {
            auto* button = row_buttons[i];
            history::PacketRow row{};
            if (i >= shown || !history::packet(rows[i], row)) { lv_obj_add_flag(button, LV_OBJ_FLAG_HIDDEN); continue; }
            char time[28], observer[52], line[148];
            timestamp(time, row.utc, false);
            station(observer, sizeof observer, registry, row.observer.data(), row.has_observer ? 32 : 0);
            std::snprintf(line, sizeof line, "%s  %s  %08" PRIx32 "/%" PRIu32 " %s  %s",
                          time, types[row.type], row.boot, row.event, row.first ? "ny" : "obs", observer);
            lv_label_set_text(lv_obj_get_child(button, 0), line);
            lv_obj_remove_flag(button, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void finish_list(const meshmon::Registry& registry, uint32_t begin, uint32_t end) {
    scanning = false;
    if (!found && !live_page) {
        enabled(older ? older_button : newer_button, false);
        return;
    }
    rows = matches;
    shown = found;
    if (!older) std::reverse(rows.begin(), rows.begin() + shown);
    draw_list(registry, begin, end);
}

void advance_list(const meshmon::Registry& registry) {
    const bool chat = current == View::Chat;
    const uint32_t begin = chat ? history::chat_begin() : history::packet_begin();
    const uint32_t end = chat ? history::chat_end() : history::packet_end();
    if (live_page && end != seen_end && !scanning) newest();
    if (!scanning) return;
    if (cursor >= begin && cursor < end) {
        if (chat) {
            while (found < 2 && cursor >= begin && cursor < end) {
                matches[found++] = cursor;
                if (older) --cursor;
                else ++cursor;
            }
        } else history::scan_packets(cursor, older, filter, events_only, matches.data(), matches.size(), found);
    }
    if (found >= (chat ? 2 : rows.size()) || cursor < begin || cursor >= end) {
        finish_list(registry, begin, end);
    }
}

void reset_content() {
    if (content) lv_obj_delete(content);
    content = lv_obj_create(root);
    lv_obj_remove_style_all(content);
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(content, 0, 43);
    lv_obj_set_size(content, W, 277);
    body = older_button = newer_button = mode_button = nullptr;
    row_buttons = {};
    charts = {};
}

void fill_packet_detail(const meshmon::Registry& registry, bool raw) {
    history::PacketRow row{};
    if (!history::packet(selected, row)) { lv_label_set_text_static(body, "Posten har roterats bort"); return; }
    char time[28];
    timestamp(time, row.utc, true);
    if (raw) {
        char text[824];
        int used = std::snprintf(text, sizeof text, "%s · %u byte\n", time, row.bytes);
        for (size_t i = 0; i < row.bytes; ++i) {
            used += std::snprintf(text + used, sizeof text - used, "%02X%c", row.raw[i], i % 16 == 15 ? '\n' : ' ');
        }
        lv_label_set_text(body, text);
        return;
    }
    const auto wire = meshmon::wire_path(row.raw.data(), row.bytes);
    char path[232] = "–";
    size_t used = 0;
    if (wire && wire->hops && row.type != 9) {
        for (size_t i = 0; i < wire->hops; ++i) {
            char prefix[7];
            hex(prefix, row.raw.data() + wire->path_offset + wire->hop_width * i, wire->hop_width);
            const auto n = std::snprintf(path + used, sizeof path - used, "%s%s", i ? " > " : "", prefix);
            if (n < 0 || size_t(n) >= sizeof path - used) break;
            used += n;
        }
    }
    char sender[60], observer[60], hash[17], rssi[24] = "okänd", snr[24] = "okänd";
    station(sender, sizeof sender, registry, row.sender.data(), row.sender_bytes);
    station(observer, sizeof observer, registry, row.observer.data(), row.has_observer ? 32 : 0);
    hex(hash, row.hash.data(), row.hash.size());
    if (row.signal.rssi != meshmon::Signal::unknown) std::snprintf(rssi, sizeof rssi, "%.1f dBm", row.signal.rssi / 10.0);
    if (row.signal.snr != meshmon::Signal::unknown) std::snprintf(snr, sizeof snr, "%.1f dB", row.signal.snr / 10.0);
    char text[624];
    std::snprintf(text, sizeof text,
        "%s\n%s · %u byte · %s\nHändelse %08" PRIx32 "/%" PRIu32 " · %s\nHash %s\nAvsändare: %s\nObservatör: %s (%s)\nRSSI %s    SNR %s\n%s: %s",
        time, types[row.type], row.bytes, routes[row.route & 3], row.boot, row.event,
        row.first ? "första observation" : "ytterligare observation", hash, sender, observer,
        directions[std::min<unsigned>(row.direction, 2)], rssi, snr,
        row.type == 9 ? "TRACE" : (row.route < 2 ? "Observerad väg" : "Återstående väg"),
        row.type == 9 ? "fältet bär SNR-värden" : path);
    lv_label_set_text(body, text);
}

void make_packet_detail(const meshmon::Registry& registry) {
    auto* scroll = lv_obj_create(content);
    lv_obj_remove_style_all(scroll);
    lv_obj_set_pos(scroll, 12, 5);
    lv_obj_set_size(scroll, 456, 221);
    lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
    body = label_at(scroll, "", 0, 0, 450);
    control(content, "Tillbaka", 12, 232, 111, [](lv_event_t*) { target = page == Content::Raw ? Content::Detail : Content::List; });
    if (page == Content::Detail) control(content, "Hexdata", 364, 232, 104, [](lv_event_t*) { target = Content::Raw; });
    fill_packet_detail(registry, page == Content::Raw);
}

void bar_chart(lv_event_t* event) {
    if (!chart_stats) return;
    auto* object = lv_event_get_target_obj(event);
    auto* layer = lv_event_get_layer(event);
    lv_area_t plot;
    lv_obj_get_coords(object, &plot);
    const bool day = lv_event_get_user_data(event) != nullptr;
    const auto hour_values = chart_stats->hour.ordered();
    const auto day_values = chart_stats->day.ordered();
    const uint32_t* values = day ? day_values.data() : hour_values.data();
    const auto count = day ? day_values.size() : hour_values.size();
    const auto peak = std::max<uint32_t>(1, *std::max_element(values, values + count));
    lv_draw_rect_dsc_t draw;
    lv_draw_rect_dsc_init(&draw);
    draw.bg_color = lv_color_hex(view_settings::dark() ? 0xff9500 : 0xe65c00);
    const int span = lv_area_get_width(&plot) / int(count);
    for (size_t i = 0; i < count; ++i) {
        const int x = plot.x1 + int(i) * span;
        if (!values[i]) continue;
        const auto h = std::max(1, int(uint64_t(values[i]) * lv_area_get_height(&plot) / peak));
        const lv_area_t rect{x, plot.y2 - h + 1, x + span - 3, plot.y2};
        lv_draw_rect(layer, &draw, &rect);
    }
}

lv_obj_t* hour_caption;
lv_obj_t* day_caption;

void make_stats() {
    control(content, stats_detail ? "Översikt" : "Typer och noder", 312, 236, 155, [](lv_event_t*) {
        stats_detail = !stats_detail;
        rebuild_stats = true;
    });
    if (stats_detail) {
        auto* scroll = lv_obj_create(content);
        lv_obj_remove_style_all(scroll);
        lv_obj_set_pos(scroll, 12, 6);
        lv_obj_set_size(scroll, 455, 222);
        lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
        body = label_at(scroll, "", 0, 0, 448);
        return;
    }
    body = label_at(content, "", 12, 6, 455, &map_text);
    hour_caption = label_at(content, "", 12, 103, 456, &map_text);
    day_caption = label_at(content, "", 12, 169, 456, &map_text);
    for (size_t i = 0; i < charts.size(); ++i) {
        auto* plot = lv_obj_create(content);
        lv_obj_remove_style_all(plot);
        lv_obj_remove_flag(plot, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(plot, 13, 119 + i * 66);
        lv_obj_set_size(plot, 452, 44);
        lv_obj_add_event_cb(plot, bar_chart, LV_EVENT_DRAW_MAIN, reinterpret_cast<void*>(i));
        charts[i] = plot;
    }
}

void update_stats(const meshmon::Registry& registry, meshmon::MonitorStats& summary,
                  const meshmon::TrafficStats& traffic, live::Status status, uint32_t presentation_drops, uint32_t seconds) {
    size_t observed = 0;
    std::array<const meshmon::Node*, 4> top{};
    for (const auto& entry : registry.nodes()) {
        const auto& node = entry.second;
        if (!node.observed_reports) continue;
        ++observed;
        for (size_t i = 0; i < top.size(); ++i) {
            if (top[i] && top[i]->observed_reports >= node.observed_reports) continue;
            std::move_backward(top.begin() + i, top.end() - 1, top.end());
            top[i] = &node;
            break;
        }
    }
    char text[704];
    if (!stats_detail) {
        std::snprintf(text, sizeof text,
             "Sedan start: %zu noder    %" PRIu32 " rapporter    %" PRIu64 " händelser"
             "\nMQTT: kö %" PRIu32 "    storlek %" PRIu32 "    fragment %" PRIu32 "    avbrott %" PRIu32
             "\nFiltrerade %" PRIu32 "    Avkodning %" PRIu64 "    SD-fel %" PRIu32
             "\nKapacitet: rutt %" PRIu64 "/%" PRIu64 "    ramar %" PRIu64 "    visning %" PRIu32
             "\nHändelser ersatta i ruttcachen: %" PRIu64,
             observed, status.reports, traffic.events, status.queue_full, status.oversized, status.malformed,
             status.interrupted, status.filtered, traffic.rejected, history::failures(), traffic.route_claim_drops,
             traffic.route_delivered_drops, traffic.frame_capacity_drops, presentation_drops, traffic.event_evictions);
        summary.hour.advance(seconds);
        summary.day.advance(seconds);
        const auto hour = summary.hour.ordered();
        const auto day = summary.day.ordered();
        lv_label_set_text_fmt(hour_caption, "Senaste timmen · 5 min/stapel · %" PRIu32, std::accumulate(hour.begin(), hour.end(), uint32_t{}));
        lv_label_set_text_fmt(day_caption, "Senaste dygnet · 1 h/stapel · %" PRIu32, std::accumulate(day.begin(), day.end(), uint32_t{}));
        chart_stats = &summary;
        for (auto* chart : charts) lv_obj_invalidate(chart);
    } else {
        size_t used = std::snprintf(text, sizeof text, "Händelser per pakettyp\n");
        size_t listed = 0;
        for (size_t i = 0; i < summary.types.size(); ++i) {
            if (!summary.types[i]) continue;
            used += std::snprintf(text + used, sizeof text - used, "%s %" PRIu32 "%s",
                                  types[i], summary.types[i], ++listed % 4 == 0 ? "\n" : "    ");
        }
        used += std::snprintf(text + used, sizeof text - used, "\n\nMest aktiva observatörer · rapporter\n");
        for (auto* node : top) {
            if (!node) break;
            char name[46];
            name_to(name, sizeof name, node->name.empty() ? std::string_view(node->key).substr(0, 12) : std::string_view(node->name));
            used += std::snprintf(text + used, sizeof text - used, "%s    %" PRIu32 "\n", name, node->observed_reports);
        }
    }
    if (std::strcmp(lv_label_get_text(body), text)) lv_label_set_text(body, text);
}
} // namespace

void navigation(lv_obj_t* parent, View active, Select select) {
    navigate_to = select;
    menu_button = control(parent, "Meny", 8, 5, 65, [](lv_event_t* event) {
        if (menu) { close_menu(); return; }
        auto* button = lv_event_get_target_obj(event);
        menu = lv_obj_create(lv_obj_get_parent(button));
        lv_obj_remove_style_all(menu);
        lv_obj_remove_flag(menu, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(menu, 158, 163);
        lv_obj_set_pos(menu, 8, 42);
        lv_obj_set_style_bg_opa(menu, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(menu, lv_color_hex(ui_palette().panel), 0);
        for (size_t i = 0; i < views.size(); ++i) {
            auto* item = button_with_label(menu, 148, 34, names[i]);
            lv_obj_set_pos(item, 5, 5 + i * 40);
            lv_obj_add_event_cb(item, [](lv_event_t* e) {
                const auto view = views[reinterpret_cast<uintptr_t>(lv_event_get_user_data(e))];
                close_menu();
                navigate_to(view);
            }, LV_EVENT_CLICKED, reinterpret_cast<void*>(i));
        }
    });
    if (active != View::Map) label_at(parent, names[static_cast<unsigned>(active)], 87, 12, 350);
}

void restyle_navigation() {
    close_menu();
    if (menu_button) style_button(menu_button);
}

void open(lv_obj_t* parent, View active) {
    root = parent;
    current = active;
    page = target = Content::List;
    last_update = 0;
    reset_content();
    if (active == View::Stats) make_stats();
    else make_list();
}

void close() {
    close_menu();
    root = content = body = mode_button = older_button = newer_button = menu_button = nullptr;
    row_buttons = {};
    charts = {};
    chart_stats = nullptr;
}

void update(int64_t now_ms, const meshmon::Registry& registry, meshmon::MonitorStats& summary,
            const meshmon::TrafficStats& traffic, live::Status status, uint32_t presentation_drops) {
    if (!root) return;
    if (target != page) {
        page = target;
        reset_content();
        if (page == Content::List) {
            make_list(true);
            draw_list(registry, history::packet_begin(), history::packet_end());
        } else make_packet_detail(registry);
    }
    if (page != Content::List) return;
    if (current == View::Stats) {
        if (rebuild_stats) { rebuild_stats = false; reset_content(); make_stats(); last_update = 0; }
        if (!last_update || now_ms - last_update >= 1000) {
            update_stats(registry, summary, traffic, status, presentation_drops, now_ms / 1000);
            last_update = now_ms;
        }
    } else if (scanning || !last_update || now_ms - last_update >= 600) {
        advance_list(registry);
        last_update = now_ms;
    }
}
} // namespace monitor_ui
