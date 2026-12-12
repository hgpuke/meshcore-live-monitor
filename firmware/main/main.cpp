#include "presentation/base_map.hpp"
#include "live.hpp"
#include "node_refresh.hpp"
#include "memory.hpp"
#include "traffic_view.hpp"
#include "touch.hpp"
#include "strip_map.hpp"
#include "sd_maintenance.hpp"
#include "detail_maps.hpp"
#include "map_library.hpp"

#include "driver/gpio.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_clk_tree.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "soc/spi_reg.h"
#include "soc/spi_struct.h"
#include "src/draw/sw/lv_draw_sw_utils.h"

#include <algorithm>
#include <cmath>
#include <cinttypes>
#include <cstdio>
#include <fstream>
#include <initializer_list>

extern "C" const lv_font_t map_text, map_text_10, map_text_14;

namespace {
constexpr char sd_root[] = "/sdcard";

constexpr int width = meshmon::Viewport::width, height = 320, draw_rows = 16;
constexpr size_t draw_bytes = width * draw_rows * sizeof(uint16_t);

// Freenove FNK0114S TFT_eSPI setup and FNK0103 SD example.
constexpr auto lcd_host = SPI2_HOST, sd_host = SPI3_HOST;
constexpr uint32_t lcd_hz = 40'000'000;
constexpr auto lcd_cs = GPIO_NUM_15, lcd_dc = GPIO_NUM_2, lcd_bl = GPIO_NUM_27;
constexpr auto touch_cs = GPIO_NUM_33, sd_cs = GPIO_NUM_5;

esp_lcd_panel_io_handle_t lcd;
SemaphoreHandle_t transfer_done;
volatile uint32_t lcd_clock_reg;
meshmon::MapData map;
StripMap strip_map;
DetailMaps details;
struct PlaceLabel {
    const std::string* name;
    lv_area_t area;
    const lv_font_t* font;
};
std::array<PlaceLabel, 48> place_labels;
size_t place_label_count = 0;
meshmon::Viewport view, requested_view;
bool view_pending = false;
int64_t navigation_started_us = 0;
int64_t detail_restore_at = 0;

constexpr size_t node_limit = 144;
meshmon::Registry registry{node_limit};
TrafficView traffic_view;
meshmon::Traffic traffic{registry, [](const meshmon::Link& link) {
    traffic_view.on_link(link, view, esp_timer_get_time() / 1000);
}, {6, 4, 12, 16}};

struct Marker {
    const meshmon::Node* node;
    meshmon::Point point;
    meshmon::Role role;
};
std::array<Marker, node_limit> markers;
size_t markers_used = 0;
uint32_t map_pixels_sent = 0;

struct RenderTiming {
    uint32_t batches = 0;
    uint32_t lvgl_us = 0, spi_us = 0, geometry_us = 0;
    uint32_t transfers = 0, bytes = 0, max_block = 0;

    void add(const RenderTiming& batch) {
        ++batches;
        lvgl_us += batch.lvgl_us;
        spi_us += batch.spi_us;
        geometry_us += batch.geometry_us;
        transfers += batch.transfers;
        bytes += batch.bytes;
        max_block = std::max(max_block, batch.max_block);
    }
};
RenderTiming measured;
lv_obj_t* events_label;
lv_obj_t* wifi_label;
lv_obj_t* mqtt_label;
lv_obj_t* reports_label;
lv_obj_t* attribution;
std::array<lv_obj_t*, 3> navigation_controls;
bool sd_ready = false, map_ready = false;
bool maintenance_requested = false, server_ready = false, stop_failed = false;
lv_obj_t* maintenance_panel = nullptr;
lv_obj_t* maintenance_info = nullptr;

void delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

spi_bus_config_t spi_bus(gpio_num_t mosi, gpio_num_t miso, gpio_num_t clock, int max_bytes = 0) {
    spi_bus_config_t bus{};
    bus.mosi_io_num = mosi;
    bus.miso_io_num = miso;
    bus.sclk_io_num = clock;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.data4_io_num = -1;
    bus.data5_io_num = -1;
    bus.data6_io_num = -1;
    bus.data7_io_num = -1;
    bus.max_transfer_sz = max_bytes;
    return bus;
}

bool color_done(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t*, void* context) {
    // Snapshot HSPI while it still has the LCD configuration, before
    // the resistive touch device can change the shared bus clock.
    lcd_clock_reg = SPI2.clock.val;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(static_cast<SemaphoreHandle_t>(context), &woken);
    return woken == pdTRUE;
}

void command(uint8_t opcode, std::initializer_list<uint8_t> data = {}) {
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(lcd, opcode, data.begin(), data.size()));
}

void init_display() {
    gpio_config_t outputs{};
    outputs.pin_bit_mask = 1ULL << lcd_bl;
    outputs.mode = GPIO_MODE_OUTPUT;
    ESP_ERROR_CHECK(gpio_config(&outputs));
    ESP_ERROR_CHECK(gpio_set_level(lcd_bl, 0));
    const auto bus = spi_bus(GPIO_NUM_13, GPIO_NUM_12, GPIO_NUM_14, draw_bytes);
    ESP_ERROR_CHECK(spi_bus_initialize(lcd_host, &bus, SPI_DMA_CH_AUTO));
    transfer_done = xSemaphoreCreateBinary();
    ESP_ERROR_CHECK(transfer_done ? ESP_OK : ESP_ERR_NO_MEM);

    esp_lcd_panel_io_spi_config_t io{};
    io.cs_gpio_num = lcd_cs;
    io.dc_gpio_num = lcd_dc;
    io.pclk_hz = lcd_hz;
    io.trans_queue_depth = 1;
    io.on_color_trans_done = color_done;
    io.user_ctx = transfer_done;
    io.lcd_cmd_bits = 8;
    io.lcd_param_bits = 8;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(lcd_host, &io, &lcd));
    install_touch(lcd_host, touch_cs);
    size_t max_transfer = 0;
    ESP_ERROR_CHECK(spi_bus_get_max_transaction_len(lcd_host, &max_transfer));
    DIAG_LOG("LCD SPI requested_hz=%" PRIu32 " DMA max_transaction=%zu B", lcd_hz, max_transfer);

    // ST7796 register sequence used by TFT_eSPI 2.5.43 in the Freenove example.
    // The board setup has no dedicated LCD reset GPIO.
    delay_ms(120);
    command(0x01);
    delay_ms(120);
    command(0x11);
    delay_ms(120);
    command(0xf0, {0xc3});
    command(0xf0, {0x96});
    command(0x36, {0x48});
    command(0x3a, {0x55}); // RGB565
    command(0xb4, {0x01});
    command(0xb6, {0x80, 0x02, 0x3b});
    command(0xe8, {0x40, 0x8a, 0x00, 0x00, 0x29, 0x19, 0xa5, 0x33});
    command(0xc1, {0x06});
    command(0xc2, {0xa7});
    command(0xc5, {0x18});
    delay_ms(120);
    command(0xe0, {0xf0, 0x09, 0x0b, 0x06, 0x04, 0x15, 0x2f, 0x54, 0x42, 0x3c, 0x17, 0x14, 0x18, 0x1b});
    command(0xe1, {0xe0, 0x09, 0x0b, 0x06, 0x04, 0x03, 0x2b, 0x43, 0x42, 0x3b, 0x16, 0x14, 0x17, 0x1b});
    delay_ms(120);
    command(0xf0, {0x3c});
    command(0xf0, {0x69});
    delay_ms(120);
    command(0x29);
    command(0x36, {0x28}); // TFT_eSPI rotation 1 and BGR panel order.
}

void flush(lv_display_t* display, const lv_area_t* area, uint8_t* pixels) {
    const auto hi = [](int coordinate) { return static_cast<uint8_t>(coordinate >> 8); };
    const auto lo = [](int coordinate) { return static_cast<uint8_t>(coordinate); };
    const auto commands_start = esp_timer_get_time();
    command(0x2a, {hi(area->x1), lo(area->x1), hi(area->x2), lo(area->x2)});
    command(0x2b, {hi(area->y1), lo(area->y1), hi(area->y2), lo(area->y2)});
    measured.spi_us += esp_timer_get_time() - commands_start;
    const auto count = lv_area_get_width(area) * lv_area_get_height(area);
    if (area->y1 < meshmon::Viewport::height) {
        map_pixels_sent += lv_area_get_width(area) *
                          (std::min<int32_t>(area->y2, meshmon::Viewport::height - 1) - area->y1 + 1);
    }
    lv_draw_sw_rgb565_swap(pixels, count);
    const auto bytes = static_cast<uint32_t>(count * sizeof(uint16_t));
    const auto color_start = esp_timer_get_time();
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_color(lcd, 0x2c, pixels, bytes));
    ESP_ERROR_CHECK(xSemaphoreTake(transfer_done, pdMS_TO_TICKS(1000)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT);
    measured.spi_us += esp_timer_get_time() - color_start;
    ++measured.transfers;
    measured.bytes += bytes;
    measured.max_block = std::max(measured.max_block, bytes);
    lv_display_flush_ready(display);
}

void log_lcd_clock() {
    uint32_t apb_hz = 0;
    ESP_ERROR_CHECK(esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_APB, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &apb_hz));
    const auto reg = lcd_clock_reg;
    const uint32_t pre = ((reg & SPI_CLKDIV_PRE_M) >> SPI_CLKDIV_PRE_S) + 1;
    const uint32_t n = ((reg & SPI_CLKCNT_N_M) >> SPI_CLKCNT_N_S) + 1;
    const uint32_t hz = (reg & SPI_CLK_EQU_SYSCLK) ? apb_hz : apb_hz / (pre * n);
    DIAG_LOG("LCD SPI actual_hz=%" PRIu32 " at DMA completion", hz);
}

void init_lvgl() {
    lv_init();
    lv_tick_set_cb([]() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); });
    auto* display = lv_display_create(width, height);
    auto* buffer = heap_caps_aligned_alloc(LV_DRAW_BUF_ALIGN, draw_bytes,
                                            MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    ESP_ERROR_CHECK(display && buffer ? ESP_OK : ESP_ERR_NO_MEM);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, nullptr, draw_bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    DIAG_LOG("LVGL RGB565 draw buffer: %zu B (%d rows)", draw_bytes, draw_rows);
}

esp_err_t mount_sd() {
    const auto bus = spi_bus(GPIO_NUM_23, GPIO_NUM_19, GPIO_NUM_18);
    const auto result = spi_bus_initialize(sd_host, &bus, SPI_DMA_CH_AUTO);
    if (result != ESP_OK) return result;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = sd_host;
    host.max_freq_khz = 4'000;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = sd_host;
    slot.gpio_cs = sd_cs;
    esp_vfs_fat_sdmmc_mount_config_t config{};
    config.max_files = 2;  // A package manifest and one validated sheet.
    sdmmc_card_t* card = nullptr;
    const auto mounted = esp_vfs_fat_sdspi_mount(sd_root, &host, &slot, &config, &card);
    if (mounted != ESP_OK) spi_bus_free(sd_host);
    return mounted;
}

void project_map();
const char* map_credit();

bool load_map() {
    char packaged[64]{};
    if (const auto slot = map_library::active_slot()) {
        std::snprintf(packaged, sizeof packaged, "/sdcard/maps/%c/%s", slot, map_library::regional);
    }
    for (const auto* path : {sd_maintenance::maps_regional_map, sd_maintenance::regional_map, static_cast<const char*>(packaged)}) {
        if (!*path) continue;
        sd_maintenance::recover_map(path);
        std::ifstream file(path, std::ios::binary);
        if (!file) continue;
        meshmon::MapData::Size size{};
        if (!meshmon::MapData::validate(file, size) || !sd_maintenance::map_fits(size)) {
            ESP_LOGW(tag, "Invalid map or insufficient heap for %s", path);
            continue;
        }
        file.clear();
        file.seekg(0);
        meshmon::MapData next_map;
        StripMap next_strip;
        if (!file || !next_map.load(file) || !next_strip.load(next_map)) continue;
        map = std::move(next_map);
        strip_map = std::move(next_strip);
        ESP_LOGI(tag, "Loaded %s: %zu places", path, map.places.size());
        return true;
    }
    return false;
}

void refresh_markers(bool reproject = false) {
    static uint64_t revision = 0;
    if (!reproject && revision == registry.revision()) return;
    revision = registry.revision();
    for (const auto& [key, node] : registry.nodes()) {
        if (!node.location) continue;
        const auto point = view.screen(meshmon::web_mercator(*node.location));
        const auto end = markers.begin() + markers_used;
        const auto marker = std::find_if(markers.begin(), end, [&](const Marker& old) { return old.node == &node; });
        if (marker == end) {
            markers[markers_used++] = {&node, point, node.role};
        } else {
            if (marker->point.x == point.x && marker->point.y == point.y && marker->role == node.role) continue;
            if (!reproject) traffic_view.damage_marker(marker->point);
            *marker = {&node, point, node.role};
        }
        if (!reproject) traffic_view.damage_marker(point);
    }
}

void apply_navigation() {
    if (!view_pending || traffic_view.navigating()) return;
    view_pending = false;
    const auto current = view.world({0, 0}), requested = requested_view.world({0, 0});
    if (view.scale() == requested_view.scale() && current.x == requested.x && current.y == requested.y) return;
    navigation_started_us = esp_timer_get_time();
    view = requested_view;
    project_map();
    lv_label_set_text_static(attribution, map_credit());
    const auto projection_us = esp_timer_get_time() - navigation_started_us;
    refresh_markers(true);
    traffic_view.navigate(view);
    DIAG_LOG("Navigation start scale=%.4f projection_us=%" PRId64, view.scale(), projection_us);
}

void drag_map(lv_event_t* event) {
    if (!map_ready) return;
    auto* input = lv_indev_active();
    if (!input) return;
    static lv_point_t last{};
    static bool tracking = false, dragging = false;
    const auto code = lv_event_get_code(event);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        tracking = false;
        return;
    }
    lv_point_t point{};
    lv_indev_get_point(input, &point);
    if (code == LV_EVENT_PRESSED) {
        last = point;
        tracking = true;
        dragging = false;
        DIAG_LOG("Touch map press x=%d y=%d", int(point.x), int(point.y));
        return;
    }
    if (!tracking) return;
    const auto dx = point.x - last.x, dy = point.y - last.y;
    if (std::abs(dx) + std::abs(dy) < (dragging ? 2 : 5)) return;
    dragging = true;
    last = point;
    requested_view.pan(dx, dy);
    view_pending = true;
}

lv_obj_t* map_button(lv_obj_t* terrain, int row, const char* text) {
    auto* button = lv_button_create(terrain);
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button, 34, 32);
    lv_obj_set_pos(button, width - 42, 8 + row * 36);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(0xf4f7f8), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(0xd4e5f3), LV_STATE_PRESSED);
    lv_obj_set_style_radius(button, 5, 0);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_set_style_border_color(button, lv_color_hex(0x9babb0), 0);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(button, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    lv_obj_set_ext_click_area(button, 2);
    auto* label = lv_label_create(button);
    lv_label_set_text_static(label, text);
    lv_obj_set_style_text_color(label, lv_color_hex(0x192c35), 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_16, 0);
    lv_obj_center(label);
    return button;
}

void navigation_buttons(lv_obj_t* terrain) {
    enum class Action { In, Out, Home };
    struct Control { const char* label; Action action; };
    static Control controls[] = {{"+", Action::In}, {"-", Action::Out}, {LV_SYMBOL_HOME, Action::Home}};
    for (size_t i = 0; i < std::size(controls); ++i) {
        auto* button = map_button(terrain, i, controls[i].label);
        navigation_controls[i] = button;
        const auto button_event = [](lv_event_t* event) {
            const auto* control = static_cast<const Control*>(lv_event_get_user_data(event));
            const auto code = lv_event_get_code(event);
            lv_point_t point{};
            if (auto* input = lv_indev_active()) lv_indev_get_point(input, &point);
            const auto* action = control->action == Action::Home ? "home" : control->label;
            DIAG_LOG("Touch button %s %s x=%d y=%d", action,
                     code == LV_EVENT_CLICKED ? "click" : code == LV_EVENT_PRESS_LOST ? "lost" : "press",
                     int(point.x), int(point.y));
            if (code != LV_EVENT_CLICKED) return;
            if (control->action == Action::Home) {
                requested_view.reset();
            } else {
                constexpr meshmon::Point center{width / 2.0, meshmon::Viewport::height / 2.0};
                constexpr auto step = meshmon::Viewport::zoom_step;
                requested_view.zoom(control->action == Action::In ? step : 1.0 / step, center);
            }
            view_pending = true;
        };
        for (const auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESS_LOST, LV_EVENT_CLICKED}) {
            lv_obj_add_event_cb(button, button_event, code, &controls[i]);
        }
    }
    if (sd_ready) {
        auto* sd = map_button(terrain, 3, "SD");
        lv_obj_add_event_cb(sd, [](lv_event_t*) { maintenance_requested = true; }, LV_EVENT_CLICKED, nullptr);
    }
}

void count_label(lv_obj_t* label, uint64_t count, const char* text) {
    const char* unit = "";
    if (count >= 1'000'000) {
        count /= 1'000'000;
        unit = "M";
    } else if (count >= 10'000) {
        count /= 1000;
        unit = "k";
    }
    lv_label_set_text_fmt(label, "%" PRIu64 "%s %s", count, unit, text);
}

void update_status(live::Status current, uint64_t events) {
    static live::Status previous{nullptr, nullptr, UINT32_MAX, 0};
    static uint64_t previous_events = UINT64_MAX;
    if (current.wifi != previous.wifi) lv_label_set_text_static(wifi_label, current.wifi);
    if (current.mqtt != previous.mqtt) lv_label_set_text_static(mqtt_label, current.mqtt);
    if (current.reports != previous.reports) count_label(reports_label, current.reports, "rapp");
    if (events != previous_events) count_label(events_label, events, "unika");
    previous = current;
    previous_events = events;
}

void log_render_timing(const char* type, const RenderTiming& timing, int64_t wall_ms) {
    ESP_LOGI(tag, "%s wall_ms=%" PRId64 " batches=%" PRIu32 " lvgl_us=%" PRIu32
             " geometry_us=%" PRIu32 " spi_us=%" PRIu32 " flushes=%" PRIu32
             " bytes=%" PRIu32 " max_block=%" PRIu32,
             type, wall_ms, timing.batches, timing.lvgl_us, timing.geometry_us, timing.spi_us,
             timing.transfers, timing.bytes, timing.max_block);
}

void render_traffic(int64_t now, live::Status status) {
    static int64_t last_log = 0;
    static uint32_t batches = 0, sum_us = 0, max_us = 0;
    static bool was_detailed = false;
    static RenderTiming partial, navigation;
    const bool detailed = diagnostics::enabled();
    if (was_detailed != detailed) {
        was_detailed = detailed;
        partial = navigation = {};
        batches = sum_us = max_us = map_pixels_sent = 0;
        last_log = now;
    }
    const bool navigating = traffic_view.navigating();
    if (traffic_view.advance(now)) {
        measured = {};
        const auto start = esp_timer_get_time();
        lv_refr_now(nullptr);
        const auto elapsed = static_cast<uint32_t>(esp_timer_get_time() - start);
        measured.lvgl_us = elapsed - measured.spi_us;
        if (!detailed) {
            map_pixels_sent = 0;
        } else if (navigating) {
            navigation.add(measured);
            if (!traffic_view.navigating()) {
                log_render_timing("Timing navigation", navigation, (esp_timer_get_time() - navigation_started_us) / 1000);
                navigation = {};
            }
        } else {
            partial.add(measured);
        }
        if (detailed) {
            ++batches;
            sum_us += elapsed;
            max_us = std::max(max_us, elapsed);
        }
    }
    if (now - last_log >= (detailed ? 10'000 : 300'000)) {
        if (detailed && partial.batches) log_render_timing("Timing partial", partial, now - last_log);
        partial = {};
        last_log = now;
        const auto& stats = traffic.stats();
        ESP_LOGI(tag, "Traffic: reports=%" PRIu32 " events=%" PRIu64 " filtered=%" PRIu32
                 " queue_full=%" PRIu32 " oversized=%" PRIu32 " malformed=%" PRIu32
                 " interrupted=%" PRIu32 " queue_peak=%" PRIu32 " rejected=%" PRIu64 " nodes=%zu",
                 status.reports, stats.events, status.filtered, status.queue_full, status.oversized,
                 status.malformed, status.interrupted, status.queue_peak, stats.rejected, registry.nodes().size());
        DIAG_LOG("Traffic detail: links=%" PRIu64 " route_capacity_drops=%" PRIu64
                 " redraws=%" PRIu32 " avg_us=%" PRIu32 " max_us=%" PRIu32 " map_px=%" PRIu32,
                 stats.links, stats.link_capacity_drops, batches, batches ? sum_us / batches : 0, max_us, map_pixels_sent);
        memory("live traffic", true);
        batches = sum_us = max_us = map_pixels_sent = 0;
    }
}

const char* map_credit() {
    return details.data() ? "© OpenStreetMap contributors" : "Made with Natural Earth";
}

bool label_overlaps(const lv_area_t& a, const lv_area_t& b, int pad = 0) {
    return a.x1 <= b.x2 + pad && b.x1 <= a.x2 + pad &&
           a.y1 <= b.y2 + pad && b.y1 <= a.y2 + pad;
}

void project_map() {
    if (!detail_restore_at) details.select(view);
    const auto* detail = details.data();
    if (!detail) strip_map.project(view);
    const auto& current = detail ? *detail : map;
    place_label_count = 0;
    constexpr lv_area_t buttons{435, 6, 474, 151};
    lv_point_t credit_size{};
    lv_text_get_size(&credit_size, map_credit(), &map_text, 0, 0, width, LV_TEXT_FLAG_EXPAND);
    const lv_area_t credit{width - 8 - credit_size.x, meshmon::Viewport::height - 18,
                           width - 1, meshmon::Viewport::height - 1};
    for (const auto tier : {0, 1, 3, 2}) {
        if ((tier >= 2 && !detail) || (tier == 2 && view.scale() < 0.4)) continue;
        const auto* font = tier == 0 ? &map_text_14 : tier == 1 ? &map_text : &map_text_10;
        for (const auto& place : current.places) {
            if (place.tier != tier || place_label_count == place_labels.size()) continue;
            const auto p = meshmon::map_screen_point(current, view, place.point);
            const int x = std::lround(p.x), y = std::lround(p.y);
            if (x < 0 || x >= width || y < 0 || y >= meshmon::Viewport::height) continue;
            const auto end = place_labels.begin() + place_label_count;
            if (std::any_of(place_labels.begin(), end, [&](const PlaceLabel& old) { return *old.name == place.name; })) {
                continue;
            }
            lv_point_t size{};
            lv_text_get_size(&size, place.name.c_str(), font, 0, 0, width, LV_TEXT_FLAG_EXPAND);
            const lv_point_t offsets[] = {{x + 4, y - 8}, {x - size.x - 4, y - 8},
                                          {x - size.x / 2, y + 5}, {x - size.x / 2, y - size.y - 5}};
            for (const auto anchor : offsets) {
                const lv_area_t bounds{anchor.x, anchor.y, anchor.x + size.x - 1, anchor.y + size.y - 1};
                if (bounds.x1 < 0 || bounds.x2 >= width ||
                    bounds.y1 < 0 || bounds.y2 >= meshmon::Viewport::height ||
                    label_overlaps(bounds, buttons, 2) || label_overlaps(bounds, credit, 2)) continue;
                if (std::any_of(place_labels.begin(), end, [&](const PlaceLabel& old) {
                        return label_overlaps(old.area, bounds, 2);
                    })) continue;
                place_labels[place_label_count++] = {&place.name, bounds, font};
                break;
            }
        }
    }
}

void draw_places(lv_layer_t* layer) {
    lv_draw_label_dsc_t label;
    lv_draw_label_dsc_init(&label);
    label.color = lv_color_hex(0x192c35);
    for (size_t i = 0; i < place_label_count; ++i) {
        const auto& place = place_labels[i];
        if (!label_overlaps(place.area, layer->_clip_area)) continue;
        label.font = place.font;
        label.text = place.name->c_str();
        lv_draw_label(layer, &label, &place.area);
    }
}

void update_map_display(const char* status) {
    lv_label_set_text_static(attribution, status);
    lv_obj_align(attribution, map_ready ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_CENTER, -8,
                 map_ready ? meshmon::Viewport::height - 16 : 0);
    for (auto* control : navigation_controls) {
        if (map_ready) lv_obj_remove_flag(control, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(control, LV_OBJ_FLAG_HIDDEN);
    }
}

void show(const char* map_status) {
    auto* screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0xf4f7f8), 0);
    auto* terrain = lv_obj_create(screen);
    lv_obj_remove_style_all(terrain);
    lv_obj_set_size(terrain, width, meshmon::Viewport::height);
    lv_obj_remove_flag(terrain, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(terrain, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(terrain, LV_OBJ_FLAG_PRESS_LOCK);
    for (const auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_PRESS_LOST, LV_EVENT_RELEASED}) {
        lv_obj_add_event_cb(terrain, drag_map, code, nullptr);
    }
    refresh_markers();
    traffic_view.attach(terrain);
    lv_obj_add_event_cb(terrain, [](lv_event_t* event) {
        if (!map_ready) return;
        auto* layer = lv_event_get_layer(event);
        const auto geometry_start = esp_timer_get_time();
        (details.data() ? details.raster() : strip_map).draw(layer, meshmon::light_base_map);
        measured.geometry_us += esp_timer_get_time() - geometry_start;
        traffic_view.draw_links(layer);
        for (size_t i = 0; i < markers_used; ++i) {
            meshmon::draw_map_node(layer, markers[i].point, markers[i].role, meshmon::light_nodes);
        }
        traffic_view.draw_pulses(layer);
        draw_places(layer);
    }, LV_EVENT_DRAW_MAIN, nullptr);
    navigation_buttons(terrain);
    attribution = lv_label_create(screen);
    lv_obj_set_style_text_color(attribution, lv_color_hex(0x192c35), 0);
    lv_obj_set_style_text_font(attribution, &map_text, 0);
    update_map_display(map_status);

    const auto status_field = [&](int x) {
        auto* label = lv_label_create(screen);
        lv_obj_set_style_text_color(label, lv_color_hex(0x192c35), 0);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_16, 0);
        lv_obj_set_pos(label, x, meshmon::Viewport::height + 7);
        return label;
    };
    wifi_label = status_field(50);
    mqtt_label = status_field(158);
    reports_label = status_field(271);
    events_label = status_field(374);
    lv_label_set_text_static(status_field(8), "LPI");
    update_status({"WiFi", "MQTT av", 0, 0}, 0);
    lv_refr_now(nullptr);
    ESP_ERROR_CHECK(gpio_set_level(lcd_bl, 1));
    memory("first frame");
    log_lcd_clock();
    map_pixels_sent = 0;
}

void update_maintenance_address() {
    char ip[16], text[32];
    const char* message = "Vantar pa WiFi";
    if (stop_failed) {
        message = "Kunde inte stoppa HTTP. Forsok igen.";
    } else if (!server_ready) {
        message = "Kunde inte starta HTTP";
    } else if (live::ip_address(ip, sizeof ip)) {
        std::snprintf(text, sizeof text, "http://%s", ip);
        message = text;
    }
    if (std::string_view(lv_label_get_text(maintenance_info)) != message) {
        lv_label_set_text(maintenance_info, message);
        ESP_LOGI(tag, "SD web %s", message);
    }
}

void open_maintenance() {
    maintenance_panel = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(maintenance_panel);
    lv_obj_remove_flag(maintenance_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(maintenance_panel, width, height);
    lv_obj_set_style_bg_opa(maintenance_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(maintenance_panel, lv_color_hex(0xf4f7f8), 0);
    auto* title = lv_label_create(maintenance_panel);
    lv_label_set_text_static(title, "SD-underhall");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -55);
    maintenance_info = lv_label_create(maintenance_panel);
    lv_label_set_text_static(maintenance_info, "Startar...");
    lv_obj_set_style_text_font(maintenance_info, &lv_font_montserrat_16, 0);
    lv_obj_center(maintenance_info);
    auto* close = lv_button_create(maintenance_panel);
    lv_obj_set_size(close, 110, 42);
    lv_obj_align(close, LV_ALIGN_CENTER, 0, 60);
    auto* label = lv_label_create(close);
    lv_label_set_text_static(label, "Avsluta");
    lv_obj_center(label);
    lv_obj_add_event_cb(close, [](lv_event_t*) { maintenance_requested = true; }, LV_EVENT_CLICKED, nullptr);
    lv_refr_now(nullptr);

    live::pause_mqtt(true);
    live::drain(traffic);
    memory("MQTT paused for SD");
    server_ready = sd_maintenance::start();
    update_maintenance_address();
    memory("SD maintenance");
}

void close_maintenance() {
    bool changed = false;
    stop_failed = !sd_maintenance::stop(changed);
    if (stop_failed) return;
    server_ready = false;
    if (changed || !map_ready) {
        details.read_manifest();
        if (load_map()) {
            map_ready = true;
        } else {
            ESP_LOGW(tag, "SD reload failed; keeping the regional fallback");
        }
        if (map_ready) {
            navigation_started_us = esp_timer_get_time();
            project_map();
            update_map_display(map_credit());
            traffic_view.navigate(view);
            memory("SD map reloaded");
        }
    }
    lv_obj_delete(maintenance_panel);
    maintenance_panel = nullptr;
    maintenance_info = nullptr;
    live::pause_mqtt(false);
    memory("SD maintenance closed");
}

void refresh_nodes_if_due() {
    static int64_t next_try = 0;
    if (!sd_ready || maintenance_panel || !live::tls_ready() || esp_timer_get_time() < next_try) return;
    live::pause_mqtt(true);
    live::drain(traffic);
    ESP_LOGI(tag, "CoreScope refresh starting; MQTT paused");
    memory("MQTT paused for HTTPS");

    const auto needs_heap = [] {
        // TLS RX alone can require a contiguous 16 KiB block. Leave room for handshake and parser allocations.
        return heap_caps_get_largest_free_block(internal) < 20 * 1024 || heap_caps_get_free_size(internal) < 52 * 1024;
    };
    bool detail_released = false, region_released = false;
    if (details.data() && needs_heap()) {
        place_label_count = 0;
        details.release();
        detail_released = true;
        memory("detail released for HTTPS");
    }
    if (map_ready && needs_heap()) {
        place_label_count = 0;
        map = {};
        strip_map = {};
        region_released = true;
        memory("regional map released for HTTPS");
    }

    const bool updated = node_refresh::refresh(registry);
    memory("CoreScope refresh finished");
    if (region_released) {
        map_ready = load_map();
        if (!map_ready) ESP_LOGW(tag, "Could not restore regional map after HTTPS");
    }
    if (detail_released || region_released) {
        // Give MQTT first use of newly freed contiguous blocks. Keep navigation
        // usable on the regional map even if the broker stays offline.
        if (detail_released && map_ready) detail_restore_at = esp_timer_get_time() + 8'000'000;
        if (map_ready) {
            navigation_started_us = esp_timer_get_time();
            project_map();
            traffic_view.navigate(view);
        }
        update_map_display(map_ready ? map_credit() : "Could not read lpi.lpm");
    }
    live::pause_mqtt(false);
    next_try = esp_timer_get_time() + (updated ? 6LL * 60 : 15LL) * 60 * 1'000'000;
}

void restore_detail_map() {
    if (!detail_restore_at || traffic_view.navigating() ||
        (!live::mqtt_online() && esp_timer_get_time() < detail_restore_at)) return;
    detail_restore_at = 0;
    if (!map_ready) return;
    navigation_started_us = esp_timer_get_time();
    project_map();
    update_map_display(map_credit());
    traffic_view.navigate(view);
}

} // namespace

extern "C" void app_main() {
    diagnostics::load();
    ESP_LOGI(tag, "MeshCore Live Monitor v0.4 (%s)", diagnostics::enabled() ? "diagnostics" : "normal");
    memory("boot");
    init_display();
    memory("display");
    init_lvgl();
    memory("LVGL");

    const auto sd = mount_sd();
    sd_ready = sd == ESP_OK;
    init_touch(sd_ready, lcd_bl);
    memory("touch");
    if (sd != ESP_OK) {
        ESP_LOGE(tag, "SD mount failed: %s", esp_err_to_name(sd));
        memory("SD failed");
        show("SD mount failed");
    } else {
        memory("SD mounted");
        map_ready = load_map();
        details.read_manifest();
        if (map_ready) project_map();
        memory(map_ready ? "LPM2 loaded" : "LPM2 failed");
        const bool nodes_ready = node_refresh::load_cache(registry);
        if (nodes_ready) {
            ESP_LOGI(tag, "Loaded %s: %zu nodes", node_refresh::cache, registry.nodes().size());
        } else {
            ESP_LOGW(tag, "Could not import %s", node_refresh::cache);
        }
        memory(nodes_ready ? "node registry imported" : "node registry failed");
        show(map_ready ? map_credit() : "Could not read lpi.lpm");
        if (map_ready && nodes_ready) memory("nodes rendered");
    }

    live::start();
    while (true) {
        lv_timer_handler();
        if (maintenance_requested) {
            maintenance_requested = false;
            if (maintenance_panel) close_maintenance();
            else open_maintenance();
        }
        refresh_nodes_if_due();
        const auto status = live::poll();
        if (maintenance_panel) {
            update_maintenance_address();
            traffic.expire(esp_timer_get_time() / 1000);
            delay_ms(20);
            continue;
        }
        restore_detail_map();
        apply_navigation();
        live::drain(traffic);
        const auto now = esp_timer_get_time() / 1000;
        traffic.expire(now);
        refresh_markers();
        update_status(status, traffic.stats().events);
        render_traffic(now, status);
        if (traffic_view.navigating() || view_pending) vTaskDelay(1);
        else delay_ms(20);
    }
}
