#include "monitor_views.hpp"
#include "history.hpp"
#include "ui_widgets.hpp"
#include "memory.hpp"
#include "esp_timer.h"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>

namespace monitor_ui {
namespace {
constexpr int W = meshmon::Viewport::width;
constexpr auto views = std::array{View::Map, View::Chat, View::Packets, View::Stats, View::Config};
constexpr const char* names[] = {"Karta", "Public Chat", "Paketmonitor", "Statistik", "Konfiguration"};
constexpr const char* types[] = {"REQ", "RESPONSE", "TXT", "ACK", "ADVERT", "GRP TXT", "GRP DATA", "ANON REQ",
                                "PATH", "TRACE", "MULTIPART", "CONTROL", "12", "13", "14", "RAW"};
constexpr const char* filter_items = "Alla typer\nREQ\nRESPONSE\nTXT\nACK\nADVERT\nGRP TXT\nGRP DATA\nANON REQ\nPATH\nTRACE\nMULTIPART\nCONTROL\n12\n13\n14\nRAW";
constexpr const char* routes[] = {"Transport Flood", "Flood", "Direct", "Transport Direct"};
constexpr const char* directions[] = {"?", "RX", "TX"};
constexpr size_t page_rows = 10, chat_rows = 8;
constexpr int header_h = 36, rail_x = 405, packet_y = 57, packet_row_h = 26;
constexpr std::array<int, 5> column_x{0, 68, 148, 298, 354};
struct PacketLine {
    char time[10], station[38], rssi[10], snr[10];
    uint8_t type;
    bool valid;
};
struct List {
    std::array<uint32_t, page_rows> rows{}, matches{};
    std::array<lv_obj_t*, chat_rows> authors{}, messages{};
    std::array<meshmon::PacketHash, chat_rows> displayed{};
    uint8_t logged = 0;
    bool follow_chat = true, positioning = false;
    lv_obj_t* area = nullptr;
};
std::unique_ptr<List> list;
std::unique_ptr<std::array<PacketLine, page_rows>> lines;
enum class Content { List, Detail, Raw };
View current;
lv_obj_t* root = nullptr;
lv_obj_t* menu = nullptr;
lv_obj_t* content = nullptr;
lv_obj_t* body = nullptr;
lv_obj_t* older_button = nullptr;
lv_obj_t* newer_button = nullptr;
lv_obj_t* mode_button = nullptr;
std::array<lv_obj_t*, 2> charts{};
Select navigate_to = nullptr;
PrepareMenu prepare_menu = nullptr;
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
        if (const auto name = registry.name(registry.get(id)); !name.empty()) name_to(text, size, name);
        else std::snprintf(text, size, "%.12s", id);
    } else std::snprintf(text, size, "%s (prefix)", id);
}

void local_time(char* out, size_t size, uint32_t utc, const char* format) {
    const auto time = static_cast<std::time_t>(utc);
    std::tm split{};
    if (!utc || !localtime_r(&time, &split)) { std::snprintf(out, size, "–"); return; }
    std::strftime(out, size, format, &split);
}

void timestamp(char (&out)[28], uint32_t utc, bool full) {
    local_time(out, sizeof out, utc, full ? "%Y-%m-%d %H:%M:%S %Z" : "%H:%M:%S");
}

void draw_text(lv_layer_t* layer, const char* text, const lv_area_t& area,
               const lv_font_t* font = &map_text_14, lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
    lv_draw_label_dsc_t draw;
    lv_draw_label_dsc_init(&draw);
    draw.font = font;
    draw.color = lv_color_hex(ui_palette().text);
    draw.text = text;
    draw.align = align;
    draw.text_local = true;
    lv_draw_label(layer, &draw, &area);
}

void rect(lv_layer_t* layer, const lv_area_t& area, uint32_t color) {
    lv_draw_rect_dsc_t draw;
    lv_draw_rect_dsc_init(&draw);
    draw.bg_color = lv_color_hex(color);
    lv_draw_rect(layer, &draw, &area);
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
    lv_obj_invalidate(list->area);
    newest();
}

void older_click(lv_event_t*) { if (!scanning && shown) scan_from(list->rows[shown - 1] - 1, true); }
void newer_click(lv_event_t*) { if (!scanning && shown) scan_from(list->rows[0] + 1, false); }

void packet_area_draw(lv_event_t* ev) {
    auto* layer = lv_event_get_layer(ev);
    lv_area_t coords;
    lv_obj_get_coords(lv_event_get_target_obj(ev), &coords);
    for (size_t i = 0; i < shown; ++i) {
        const auto& row = (*lines)[i];
        const int y = coords.y1 + int(i) * packet_row_h;
        if (!row.valid || y + packet_row_h <= layer->_clip_area.y1 || y > layer->_clip_area.y2) continue;
        const char* parts[] = {row.time, types[row.type], row.station, row.rssi, row.snr};
        for (size_t column = 0; column < column_x.size(); ++column) {
            const int x = coords.x1 + column_x[column];
            const int right = column + 1 < column_x.size() ? coords.x1 + column_x[column + 1] - 4 : coords.x2;
            draw_text(layer, parts[column], {x, y + 4, right, y + packet_row_h - 2}, &map_text);
        }
        rect(layer, {coords.x1, y + packet_row_h - 1, coords.x2, y + packet_row_h - 1}, ui_palette().border);
    }
}

void make_list(bool resume = false) {
    if (!resume) shown = 0;
    auto* rail = lv_obj_create(content);
    lv_obj_remove_style_all(rail);
    lv_obj_remove_flag(rail, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(rail, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(rail, rail_x, header_h);
    lv_obj_set_size(rail, W - rail_x, 320 - header_h);
    lv_obj_set_style_bg_opa(rail, LV_OPA_20, 0);
    lv_obj_set_style_bg_color(rail, lv_color_hex(ui_palette().border), 0);
    older_button = control(content, "Äldre", rail_x + 5, 47, 65, older_click);
    newer_button = control(content, "Nyare", rail_x + 5, 94, 65, newer_click);
    control(content, "Senaste", rail_x + 5, 141, 65, [](lv_event_t*) {
        list->follow_chat = true;
        newest();
    });
    body = label_at(content, "", 8, 41, rail_x - 17);
    list->area = lv_obj_create(content);
    lv_obj_remove_style_all(list->area);
    lv_obj_set_size(list->area, rail_x - 17, 319 - (current == View::Chat ? header_h : packet_y));
    if (current == View::Chat) {
        lv_obj_set_pos(list->area, 8, header_h);
        lv_obj_set_scroll_dir(list->area, LV_DIR_VER);
        lv_obj_set_flex_flow(list->area, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(list->area, 0, 0);
        const auto scroll_event = [](lv_event_t* ev) {
            if (!live_page || list->positioning) return;
            list->follow_chat = lv_event_get_code(ev) == LV_EVENT_SCROLL_END &&
                                lv_obj_get_scroll_bottom(list->area) <= 3;
        };
        lv_obj_add_event_cb(list->area, scroll_event, LV_EVENT_SCROLL_BEGIN, nullptr);
        lv_obj_add_event_cb(list->area, scroll_event, LV_EVENT_SCROLL_END, nullptr);
        const auto accent = view_settings::dark() ? 0x93d0ff : 0x205683;
        for (size_t i = 0; i < chat_rows; ++i) {
            auto* sender = list->authors[i] = label_at(list->area, "", 0, 0, rail_x - 17);
            lv_obj_set_style_text_color(sender, lv_color_hex(accent), 0);
            lv_obj_set_style_pad_top(sender, 4, 0);
            lv_label_set_long_mode(sender, LV_LABEL_LONG_DOT);
            lv_obj_set_height(sender, 21);
            auto* line = list->messages[i] = label_at(list->area, "", 0, 0, rail_x - 17);
            lv_obj_set_style_pad_bottom(line, 5, 0);
            lv_obj_set_style_border_width(line, 1, 0);
            lv_obj_set_style_border_side(line, LV_BORDER_SIDE_BOTTOM, 0);
            lv_obj_set_style_border_color(line, lv_color_hex(ui_palette().border), 0);
            lv_obj_add_flag(sender, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN);
        }
    } else {
        lv_obj_set_pos(body, 8, packet_y + 6);
        lv_obj_set_pos(list->area, 8, packet_y);
        lv_obj_remove_flag(list->area, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(list->area, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(list->area, packet_area_draw, LV_EVENT_DRAW_MAIN, nullptr);
        lv_obj_add_event_cb(list->area, [](lv_event_t* ev) {
            if (scanning) return;
            auto* input = lv_indev_active();
            if (!input) return;
            lv_point_t p;
            lv_indev_get_point(input, &p);
            lv_area_t bounds;
            lv_obj_get_coords(lv_event_get_target_obj(ev), &bounds);
            if (p.y < bounds.y1) return;
            const size_t row = (p.y - bounds.y1) / packet_row_h;
            if (row < shown && (*lines)[row].valid) {
                selected = list->rows[row];
                target = Content::Detail;
            }
        }, LV_EVENT_CLICKED, nullptr);
        static const char* headings[] = {"Tid", "Typ", "Nod", "RSSI", "SNR"};
        for (size_t i = 0; i < column_x.size(); ++i)
            label_at(content, headings[i], 8 + column_x[i], 38, 65, &map_text);
        auto* types_menu = lv_dropdown_create(content);
        lv_obj_set_size(types_menu, 104, 29);
        lv_obj_set_pos(types_menu, 153, 4);
        lv_obj_set_style_pad_all(types_menu, 5, 0);
        lv_obj_set_style_text_font(types_menu, &map_text, 0);
        lv_obj_set_style_bg_color(types_menu, lv_color_hex(ui_palette().panel), 0);
        lv_obj_set_style_border_color(types_menu, lv_color_hex(ui_palette().border), 0);
        color_text(types_menu);
        lv_dropdown_set_symbol(types_menu, "v");
        lv_dropdown_set_options_static(types_menu, filter_items);
        lv_dropdown_set_selected(types_menu, filter + 1);
        auto* options = lv_dropdown_get_list(types_menu);
        lv_obj_set_style_bg_color(options, lv_color_hex(ui_palette().panel), 0);
        lv_obj_set_style_bg_color(options, lv_color_hex(ui_palette().pressed), LV_PART_SELECTED);
        lv_obj_set_style_text_color(options, lv_color_hex(ui_palette().text), LV_PART_SELECTED);
        lv_obj_set_style_text_font(options, &map_text_14, 0);
        lv_obj_set_style_pad_ver(options, 4, 0);
        lv_obj_set_style_text_line_space(options, 12, 0);
        color_text(options);
        lv_obj_add_event_cb(types_menu, [](lv_event_t* e) {
            filter = int(lv_dropdown_get_selected(lv_event_get_target_obj(e))) - 1;
            change_selection();
        }, LV_EVENT_VALUE_CHANGED, nullptr);
        mode_button = control(content, events_only ? "Händelser" : "Observationer", 265, 4, 132, [](lv_event_t*) {
            events_only = !events_only;
            lv_label_set_text_static(lv_obj_get_child(mode_button, 0), events_only ? "Händelser" : "Observationer");
            change_selection();
        });
        lv_obj_set_height(mode_button, 29);
    }
    enabled(older_button, false);
    enabled(newer_button, false);
    if (!resume) newest();
}

void draw_chat() {
    uint8_t readable = 0;
    if (shown) history::read_chat_page(list->rows[0], shown, [](size_t index, const history::ChatRow& row, void* context) {
        const auto i = shown - 1 - index;
        const auto bit = uint8_t(1u << i);
        *static_cast<uint8_t*>(context) |= bit;
        if (list->displayed[i] != row.hash) list->logged &= ~bit;
        list->displayed[i] = row.hash;
        auto* sender = list->authors[i];
        auto* message = list->messages[i];
        auto text = row.message.text;
        text.back() = 0;
        const std::string_view full(text.data());
        const auto delim = full.find(": ");
        char author[88];
        name_to(author, sizeof author, delim == full.npos || delim == 0 ? "Okänd avsändare" : full.substr(0, delim));
        const auto* payload = delim == full.npos ? full.data() : full.data() + delim + 2;
        if (std::strcmp(lv_label_get_text(sender), author) != 0) lv_label_set_text(sender, author);
        if (std::strcmp(lv_label_get_text(message), payload) != 0) lv_label_set_text(message, payload);
        lv_obj_remove_flag(sender, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(message, LV_OBJ_FLAG_HIDDEN);
    }, &readable);
    for (size_t i = 0; i < chat_rows; ++i) {
        if (readable & (1u << i)) continue;
        lv_obj_add_flag(list->authors[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(list->messages[i], LV_OBJ_FLAG_HIDDEN);
    }
    list->positioning = true;
    lv_obj_update_layout(list->area);
    const int32_t y = older ? lv_obj_get_scroll_y(list->area) + lv_obj_get_scroll_bottom(list->area) : 0;
    lv_obj_scroll_to_y(list->area, std::max<int32_t>(0, y), LV_ANIM_OFF);
    list->positioning = false;
}

void log_visible_chat() {
    if (!diagnostics::enabled() || !shown) return;
    lv_area_t viewport;
    lv_obj_get_coords(list->area, &viewport);
    for (size_t i = 0; i < shown; ++i) {
        const auto bit = uint8_t(1u << i);
        if ((list->logged & bit) || lv_obj_has_flag(list->messages[i], LV_OBJ_FLAG_HIDDEN)) continue;
        lv_area_t row;
        lv_obj_get_coords(list->messages[i], &row);
        if (row.y1 > viewport.y2 || row.y2 < viewport.y1) continue;
        list->logged |= bit;
        DIAG_LOG("Chat visible hash=%s t_ms=%" PRId64, meshmon::hash_text(list->displayed[i]).c_str(),
                 esp_timer_get_time() / 1000);
    }
}

void draw_packets(const meshmon::Registry& registry) {
    for (size_t i = 0; i < shown; ++i) {
        auto& line = (*lines)[i];
        history::PacketRow row{};
        line.valid = history::packet(list->rows[i], row);
        if (!line.valid) continue;
        local_time(line.time, sizeof line.time, row.utc, "%H:%M:%S");
        station(line.station, sizeof line.station, registry, row.observer.data(), row.has_observer ? 32 : 0);
        size_t length = std::strlen(line.station);
        lv_point_t size{};
        lv_text_get_size(&size, line.station, &map_text, 0, 0, 146, LV_TEXT_FLAG_EXPAND);
        while (length && size.x > 146) {
            do { --length; } while (length && (static_cast<uint8_t>(line.station[length]) & 0xc0) == 0x80);
            line.station[length] = 0;
            lv_text_get_size(&size, line.station, &map_text, 0, 0, 146, LV_TEXT_FLAG_EXPAND);
        }
        if (row.signal.rssi == meshmon::Signal::unknown) std::strcpy(line.rssi, "–");
        else std::snprintf(line.rssi, sizeof line.rssi, "%d", int(row.signal.rssi / 10));
        if (row.signal.snr == meshmon::Signal::unknown) std::strcpy(line.snr, "–");
        else std::snprintf(line.snr, sizeof line.snr, "%.1f", row.signal.snr / 10.0);
        line.type = row.type;
    }
    lv_obj_invalidate(list->area);
}

void draw_list(const meshmon::Registry* registry, uint32_t begin, uint32_t end) {
    enabled(older_button, shown && list->rows[shown - 1] > begin);
    enabled(newer_button, shown && list->rows[0] + 1 < end);
    lv_label_set_text_static(body, shown ? "" : history::available() ? "Ingen historik för urvalet" : "Historiklagring saknas");
    if (current == View::Chat) draw_chat();
    else draw_packets(*registry);
}

void advance_list(const meshmon::Registry* registry) {
    const bool chat = current == View::Chat;
    const auto begin = chat ? history::chat_begin() : history::packet_begin();
    const auto end = chat ? history::chat_end() : history::packet_end();
    if (live_page && (!chat || list->follow_chat) && end != seen_end && !scanning) newest();
    if (!scanning) return;
    if (cursor >= begin && cursor < end) {
        if (chat) {
            while (found < chat_rows && cursor >= begin && cursor < end) {
                list->matches[found++] = cursor;
                if (older) --cursor;
                else ++cursor;
            }
        } else history::scan_packets(cursor, older, filter, events_only, list->matches.data(), page_rows, found);
    }
    if (found < (chat ? chat_rows : page_rows) && cursor >= begin && cursor < end) return;
    scanning = false;
    if (!found && !live_page) {
        enabled(older ? older_button : newer_button, false);
        return;
    }
    list->rows = list->matches;
    shown = found;
    if (!older) std::reverse(list->rows.begin(), list->rows.begin() + shown);
    draw_list(registry, begin, end);
}

void reset_content() {
    const auto index = content ? lv_obj_get_index(content) : 0;
    if (content) lv_obj_delete(content);
    content = lv_obj_create(root);
    lv_obj_remove_style_all(content);
    lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(content, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(content, W, 320);
    lv_obj_move_to_index(content, index);
    body = older_button = newer_button = mode_button = nullptr;
    charts = {};
}

void format_signal(char (&text)[24], int16_t value, const char* unit) {
    if (value == meshmon::Signal::unknown) return;
    const auto magnitude = std::abs(int(value));
    std::snprintf(text, sizeof text, "%s%d.%d %s", value < 0 ? "-" : "", magnitude / 10, magnitude % 10, unit);
}

void fill_packet_detail(const meshmon::Registry& registry, bool raw) {
    history::PacketRow row{};
    if (!history::packet(selected, row)) { lv_label_set_text_static(body, "Posten har roterats bort"); return; }
    char time[28], text[824];
    timestamp(time, row.utc, true);
    if (raw) {
        constexpr char digits[] = "0123456789ABCDEF";
        const auto n = std::snprintf(text, sizeof text, "%s · %u byte\n", time, row.bytes);
        if (n < 0 || size_t(n) + row.bytes * 3 >= sizeof text) return;
        auto* out = text + n;
        for (size_t i = 0; i < row.bytes; ++i) {
            *out++ = digits[row.raw[i] >> 4];
            *out++ = digits[row.raw[i] & 15];
            *out++ = i % 16 == 15 ? '\n' : ' ';
        }
        *out = 0;
    } else {
        const auto wire = meshmon::wire_path(row.raw.data(), row.bytes);
        char sender[60], observer[60], hash[17], rssi[24] = "okänd", snr[24] = "okänd";
        station(sender, sizeof sender, registry, row.sender.data(), row.sender_bytes);
        station(observer, sizeof observer, registry, row.observer.data(), row.has_observer ? 32 : 0);
        hex(hash, row.hash.data(), row.hash.size());
        format_signal(rssi, row.signal.rssi, "dBm");
        format_signal(snr, row.signal.snr, "dB");
        const auto n = std::snprintf(text, sizeof text,
            "%s\n%s · %u byte · %s\nHändelse %08" PRIx32 "/%" PRIu32 " · %s\nHash %s\nAvsändare: %s\nObservatör: %s (%s)\nRSSI %s    SNR %s\n%s: ",
            time, types[row.type], row.bytes, routes[row.route & 3], row.boot, row.event,
            row.first ? "första observation" : "ytterligare observation", hash, sender, observer,
            directions[std::min<unsigned>(row.direction, 2)], rssi, snr,
            row.type == 9 ? "TRACE" : (row.route < 2 ? "Observerad väg" : "Återstående väg"));
        if (n < 0 || size_t(n) >= sizeof text) return;
        auto used = size_t(n);
        if (wire && wire->hops && row.type != 9) {
            for (size_t i = 0; i < wire->hops; ++i) {
                const size_t needed = wire->hop_width * 2 + (i ? 3 : 0);
                if (needed >= sizeof text - used) break;
                if (i) {
                    std::memcpy(text + used, " > ", 3);
                    used += 3;
                }
                hex(text + used, row.raw.data() + wire->path_offset + wire->hop_width * i, wire->hop_width);
                used += wire->hop_width * 2;
            }
        } else std::snprintf(text + used, sizeof text - used, "%s", row.type == 9 ? "fältet bär SNR-värden" : "–");
    }
    lv_label_set_text(body, text);
}

void make_packet_detail(const meshmon::Registry& registry) {
    auto* scroll = lv_obj_create(content);
    lv_obj_remove_style_all(scroll);
    lv_obj_set_pos(scroll, 12, 42);
    lv_obj_set_size(scroll, 456, 228);
    lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
    body = label_at(scroll, "", 0, 0, 450);
    control(content, "Tillbaka", 12, 278, 111, [](lv_event_t*) { target = page == Content::Raw ? Content::Detail : Content::List; });
    if (page == Content::Detail) control(content, "Hexdata", 364, 278, 104, [](lv_event_t*) { target = Content::Raw; });
    fill_packet_detail(registry, page == Content::Raw);
}

template<size_t N, uint32_t Seconds>
struct Buckets {
    static constexpr uint32_t step = Seconds;
    std::array<uint32_t, N> counts{};
    uint32_t first = 0;
    void advance(uint32_t utc) {
        const auto start = utc / step - (N - 1);
        const auto shift = start - first;
        if (shift >= N) counts = {};
        else if (shift) {
            std::move(counts.begin() + shift, counts.end(), counts.begin());
            std::fill(counts.end() - shift, counts.end(), 0);
        }
        first = start;
    }
    void add(uint32_t utc) {
        const auto index = utc / step - first;
        if (index < N) ++counts[index];
    }
};

struct Activity {
    Buckets<12, 300> hour;
    Buckets<24, 3600> day;
    uint32_t past = 0, tail = 0, snapshot = 0, oldest = 0, begin = 0, time = 0;
    bool broken = false, older_than_view = false;

    bool loading() const { return past >= begin && past < snapshot; }
    void read(uint32_t utc) {
        if (!utc) return;
        const auto start = history::packet_begin(), end = history::packet_end();
        if (!time || utc < time) {
            *this = {};
            past = end - 1;
            tail = snapshot = end;
        }
        if (begin != start) {
            if (begin && ((past >= begin && past < start) || tail < start)) broken = true;
            begin = start;
            if (history::packet_log_rotated()) {
                history::PacketRow row{};
                oldest = history::packet(begin, row) && row.utc ? row.utc : UINT32_MAX;
            }
        }
        time = utc;
        hour.advance(utc);
        day.advance(utc);
        const auto add = [](uint32_t seconds, void* context) {
            auto& activity = *static_cast<Activity*>(context);
            activity.hour.add(seconds);
            activity.day.add(seconds);
            return true;
        };
        tail = std::max(tail, begin);
        if (tail < end) broken |= !history::scan_events(tail, false, begin, end, add, this);
        if (loading()) {
            broken |= !history::scan_events(past, true, begin, snapshot, [](uint32_t seconds, void* context) {
                auto& activity = *static_cast<Activity*>(context);
                if (seconds / activity.day.step < activity.day.first) {
                    activity.older_than_view = true;
                    return false;
                }
                activity.hour.add(seconds);
                activity.day.add(seconds);
                return true;
            }, this);
            if (older_than_view) past = 0;
        }
    }

    bool complete(uint32_t slot, uint32_t step) const {
        return !loading() && !broken && slot * step >= oldest && chart_stats && chart_stats->complete(slot, step);
    }
};
std::unique_ptr<Activity> activity;
lv_obj_t* graph_legend = nullptr;

template<class Series>
void plot_buckets(lv_layer_t* layer, lv_area_t box, const Series& series, const char* title) {
    draw_text(layer, title, {box.x1, box.y1, box.x2, box.y1 + 14}, &map_text);
    if (!activity->time || !history::available()) {
        draw_text(layer, history::available() ? "Väntar på synkad klocka" : "Historiklagring saknas",
                  {box.x1, box.y1 + 24, box.x2, box.y1 + 45});
        return;
    }
    const int left = box.x1 + 36, right = box.x2 - 5, top = box.y1 + 18, bottom = box.y2 - 13;
    const auto count = series.counts.size();
    const auto peak = *std::max_element(series.counts.begin(), series.counts.end());
    uint32_t unit = 1;
    while (peak > 10 * unit) unit *= 10;
    const uint32_t scale = peak <= 2 * unit ? 2 * unit : peak <= 4 * unit ? 4 * unit : 10 * unit;
    for (int i = 0; i <= 2; ++i) {
        const auto y = bottom - (bottom - top) * i / 2;
        rect(layer, {left, y, right, y}, ui_palette().border);
        char value[12];
        std::snprintf(value, sizeof value, "%" PRIu32, i * scale / 2);
        draw_text(layer, value, {box.x1, y - 5, left - 5, y + 6}, &map_text_10, LV_TEXT_ALIGN_RIGHT);
    }
    rect(layer, {left, top, left, bottom}, ui_palette().border);
    for (size_t i = 0; i < count; ++i) {
        const int x = left + 1 + (right - left) * int(i) / int(count);
        const int next = left + (right - left) * int(i + 1) / int(count);
        const bool full = activity->complete(series.first + i, series.step);
        const auto value = series.counts[i];
        if (value) {
            const int h = std::max(1, int(value * (bottom - top) / scale));
            const uint32_t color = full ? (view_settings::dark() ? 0xff9500 : 0xe65c00) : ui_palette().border;
            rect(layer, {x + 1, bottom - h, next - 1, bottom - 1}, color);
        } else if (!full) {
            rect(layer, {x + 3, bottom - 4, next - 3, bottom - 4}, ui_palette().text);
        }
    }
    for (size_t i = 0; i <= count; i += count / 4) {
        const int x = left + (right - left) * int(i) / int(count);
        char clock[8];
        local_time(clock, sizeof clock, (series.first + i) * series.step, "%H:%M");
        const auto label_x = std::clamp<int32_t>(x - 15, box.x1, box.x2 - 31);
        rect(layer, {x, bottom, x, bottom + 3}, ui_palette().border);
        draw_text(layer, clock, {label_x, bottom + 3, label_x + 31, box.y2}, &map_text_10, LV_TEXT_ALIGN_CENTER);
    }
}

void bar_chart(lv_event_t* event) {
    if (!activity) return;
    lv_area_t box;
    lv_obj_get_coords(lv_event_get_target_obj(event), &box);
    auto* layer = lv_event_get_layer(event);
    if (lv_event_get_user_data(event)) {
        plot_buckets(layer, box, activity->day, "Senaste 24 timmarna · unika händelser per timme");
    } else {
        plot_buckets(layer, box, activity->hour, "Senaste timmen · unika händelser per 5 min");
    }
}

void make_stats() {
    control(content, stats_detail ? "Översikt" : "Typer och noder", 250, 4, 147, [](lv_event_t*) {
        stats_detail = !stats_detail;
        rebuild_stats = true;
    });
    if (stats_detail) {
        auto* scroll = lv_obj_create(content);
        lv_obj_remove_style_all(scroll);
        lv_obj_set_pos(scroll, 8, 41);
        lv_obj_set_size(scroll, 464, 271);
        lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
        body = label_at(scroll, "", 0, 0, 458);
        return;
    }
    body = label_at(content, "", 8, 40, 464, &map_text);
    graph_legend = label_at(content, "", 8, 301, 464, &map_text_10);
    if (!activity) {
        lv_label_set_text_static(graph_legend, "Otillräckligt arbetsminne för diagrammen");
        return;
    }
    for (size_t i = 0; i < charts.size(); ++i) {
        auto* plot = lv_obj_create(content);
        lv_obj_remove_style_all(plot);
        lv_obj_remove_flag(plot, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(plot, 8, 113 + i * 94);
        lv_obj_set_size(plot, 464, 91);
        lv_obj_add_event_cb(plot, bar_chart, LV_EVENT_DRAW_MAIN, reinterpret_cast<void*>(i));
        charts[i] = plot;
    }
}

void update_stats(const meshmon::Registry& registry, meshmon::MonitorStats& summary,
                  const meshmon::TrafficStats& traffic, live::Status status, uint32_t presentation_drops) {
    size_t observed = 0;
    std::array<meshmon::NodeId, 4> top{};
    for (size_t i = 1; i <= registry.size(); ++i) {
        const auto id = meshmon::NodeId(i);
        const auto reports = registry.activity(id).reports;
        if (!reports) continue;
        ++observed;
        for (size_t j = 0; j < top.size(); ++j) {
            if (registry.activity(top[j]).reports >= reports) continue;
            std::move_backward(top.begin() + j, top.end() - 1, top.end());
            top[j] = id;
            break;
        }
    }
    char text[704];
    if (!stats_detail) {
        std::snprintf(text, sizeof text,
             "Sedan start: %zu noder    %" PRIu32 " rapporter    %" PRIu64 " händelser"
             "\nMQTT: kö %" PRIu32 "    storlek %" PRIu32 "    fragment %" PRIu32 "    avbrott %" PRIu32
             "\nFiltrerade %" PRIu32 "    Avkodning %" PRIu64 "    Historikfel %" PRIu32
             "\nKapacitet: rutt %" PRIu64 "/%" PRIu64 "    ramar %" PRIu64 "    visning %" PRIu32
             "\nHändelser ersatta i ruttcachen: %" PRIu64,
             observed, status.reports, traffic.events, status.queue_full, status.oversized, status.malformed,
             status.interrupted, status.filtered, traffic.rejected, history::failures(), traffic.route_claim_drops,
             traffic.route_delivered_drops, traffic.frame_capacity_drops, presentation_drops, traffic.event_evictions);
        chart_stats = &summary;
        if (activity) {
            lv_label_set_text_static(graph_legend, activity->loading() ? "Läser historik ..."
                : "Grå = ofullständigt intervall  ·  streck = data saknas  ·  svensk tid");
            for (auto* chart : charts) lv_obj_invalidate(chart);
        }
    } else {
        size_t used = std::snprintf(text, sizeof text, "Händelser per pakettyp\n");
        size_t listed = 0;
        for (size_t i = 0; i < summary.types.size(); ++i) {
            if (!summary.types[i]) continue;
            used += std::snprintf(text + used, sizeof text - used, "%s %" PRIu32 "%s",
                                  types[i], summary.types[i], ++listed % 4 == 0 ? "\n" : "    ");
        }
        used += std::snprintf(text + used, sizeof text - used, "\n\nMest aktiva observatörer · rapporter\n");
        for (auto node : top) {
            if (!node) break;
            char name[46];
            name_to(name, sizeof name, registry.name(node).empty() ? registry.key(node).substr(0, 12) : registry.name(node));
            used += std::snprintf(text + used, sizeof text - used, "%s    %" PRIu32 "\n", name, registry.activity(node).reports);
        }
    }
    if (std::strcmp(lv_label_get_text(body), text)) lv_label_set_text(body, text);
}
} // namespace

bool menu_open() { return menu != nullptr; }

void navigation(lv_obj_t* parent, View active, Select select, PrepareMenu prepare) {
    navigate_to = select;
    prepare_menu = prepare;
    if (active != View::Map) {
        auto* header = lv_obj_create(parent);
        lv_obj_remove_style_all(header);
        lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(header, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(header, W, header_h);
        lv_obj_set_style_bg_color(header, lv_color_hex(ui_palette().pressed), 0);
        lv_obj_set_style_bg_opa(header, LV_OPA_COVER, 0);
        lv_obj_move_to_index(header, 0);
    }
    auto* menu_button = control(parent, "Meny", rail_x + 2, 4, 68, [](lv_event_t* event) {
        if (menu) { close_menu(); return; }
        if (!prepare_menu()) return;
        auto* button = lv_event_get_target_obj(event);
        menu = lv_obj_create(lv_obj_get_parent(button));
        lv_obj_remove_style_all(menu);
        lv_obj_remove_flag(menu, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(menu, 166, 204);
        lv_obj_set_pos(menu, W - 170, 39);
        lv_obj_set_style_bg_opa(menu, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(menu, lv_color_hex(ui_palette().panel), 0);
        for (size_t i = 0; i < views.size(); ++i) {
            auto* item = button_with_label(menu, 156, 34, names[i]);
            lv_obj_set_pos(item, 5, 5 + i * 40);
            lv_obj_add_event_cb(item, [](lv_event_t* e) {
                const auto view = views[reinterpret_cast<uintptr_t>(lv_event_get_user_data(e))];
                close_menu();
                navigate_to(view);
            }, LV_EVENT_CLICKED, reinterpret_cast<void*>(i));
        }
        memory("menu opened");
    });
    lv_obj_set_height(menu_button, 30);
    if (active != View::Map) label_at(parent, names[static_cast<unsigned>(active)], 8, 9, 142, &lv_font_montserrat_16);
}

void open(lv_obj_t* parent, View active) {
    root = parent;
    current = active;
    page = target = Content::List;
    last_update = 0;
    reset_content();
    if (active == View::Stats) {
        activity.reset(new (std::nothrow) Activity{});
        make_stats();
    } else {
        list.reset(new (std::nothrow) List{});
        if (active == View::Packets) lines.reset(new (std::nothrow) std::array<PacketLine, page_rows>{});
        if (list && (active == View::Chat || lines)) make_list();
        else {
            list.reset();
            label_at(content, "Otillräckligt arbetsminne för historiken", 8, 45, 460);
        }
    }
}

void close() {
    close_menu();
    root = content = body = mode_button = older_button = newer_button = nullptr;
    list.reset();
    lines.reset();
    charts = {};
    chart_stats = nullptr;
    activity.reset();
}

void refresh_latest_chat() {
    if (!root || current != View::Chat || !list || !live_page || !list->follow_chat ||
        (!scanning && history::chat_end() == seen_end)) return;
    newest();
    advance_list(nullptr);
    lv_refr_now(nullptr);
    log_visible_chat();
}

void update(int64_t now_ms, const meshmon::Registry& registry, meshmon::MonitorStats& summary,
            const meshmon::TrafficStats& traffic, live::Status status, uint32_t presentation_drops) {
    if (!root || (current != View::Stats && !list)) return;
    if (target != page) {
        page = target;
        reset_content();
        if (page == Content::List) {
            make_list(true);
            draw_list(&registry, history::packet_begin(), history::packet_end());
        } else make_packet_detail(registry);
    }
    if (page != Content::List) return;
    if (current == View::Stats) {
        const auto utc = std::time(nullptr);
        if (activity && !stats_detail && utc >= 1577836800 && utc <= UINT32_MAX) activity->read(utc);
        if (rebuild_stats) { rebuild_stats = false; reset_content(); make_stats(); last_update = 0; }
        if (!last_update || now_ms - last_update >= 1000) {
            update_stats(registry, summary, traffic, status, presentation_drops);
            last_update = now_ms;
        }
    } else if (scanning || !last_update || now_ms - last_update >= 600) {
        if (current == View::Chat) log_visible_chat();
        advance_list(&registry);
        last_update = now_ms;
    }
}
} // namespace monitor_ui
