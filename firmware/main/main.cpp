#include "presentation/base_map.hpp"
#include "live.hpp"
#include "node_refresh.hpp"
#include "view_settings.hpp"
#include "monitor_views.hpp"
#include "ui_widgets.hpp"
#include "history.hpp"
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
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <initializer_list>
#include <new>

extern "C" const lv_font_t map_text, map_text_10, map_text_14;

namespace {
using monitor_ui::ui_palette;
using monitor_ui::View;
using monitor_ui::style_button;
using monitor_ui::button_with_label;
using monitor_ui::View;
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
meshmon::UrbanMap urban_map;
StripMap::SettlementDraw settlements_drawn;
bool report_settlements = false, settlements_painted = false;
char regional_map_path[64]{};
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

constexpr size_t node_edit_budget = 32;
meshmon::Registry registry{node_edit_budget, node_refresh::partition_bytes, node_refresh::can_grow};
TrafficView traffic_view{registry};
meshmon::MonitorStats summary;
void record_activity(meshmon::NodeId node, int64_t time_ms, const meshmon::Signal* signal);
void record_report(const meshmon::Observation& report, uint64_t event, bool first, int64_t time_ms) {
    registry.count_report(report.observer);
    if (first) summary.event(report.packet.type);
    history::record(report, registry, static_cast<uint32_t>(event), first, time_ms);
}
meshmon::Traffic traffic{registry, [](const meshmon::Link& link) {
    traffic_view.on_link(link, view, esp_timer_get_time() / 1000);
}, {6, 32, 32, 16, 512}, record_activity, record_report};

void sample_main_stack(const char* phase) {
    static_assert(sizeof(StackType_t) == 1, "The stack high-water mark is logged in bytes");
    if (!diagnostics::enabled()) return;
    static unsigned lowest = UINT32_MAX;
    const auto unused = unsigned(uxTaskGetStackHighWaterMark(nullptr));
    if (unused < lowest) {
        lowest = unused;
        DIAG_LOG("Main stack minimum: phase=%s unused=%u B", phase, unused);
    }
}

int64_t last_mqtt_ingest_us = 0;

void drain_live() {
    int processed = 0;
    for (; processed < 4 && live::drain_one(traffic); ++processed) {
        if (history::batch_ready()) {
            sample_main_stack("MQTT ingest");
            monitor_ui::refresh_latest_chat();
            history::flush_due(esp_timer_get_time() / 1000, true);
            sample_main_stack("chat and history flush");
        }
    }
    if (processed) {
        last_mqtt_ingest_us = esp_timer_get_time();
        sample_main_stack("MQTT ingest");
    }
    monitor_ui::refresh_latest_chat();
}


struct Marker {
    meshmon::NodeId node = 0;
    int16_t x = 0, y = 0;
    meshmon::Role role{};
    meshmon::Point point() const { return {double(x), double(y)}; }
    bool operator==(const Marker& other) const {
        return node == other.node && x == other.x && y == other.y && role == other.role;
    }
};
std::vector<Marker> markers;
bool markers_cached = false;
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
View active_view = View::Map, requested_main = View::Map;
lv_obj_t* main_root;
lv_obj_t* attribution;
lv_obj_t* startup_status;
int64_t startup_until;
lv_obj_t* config_status;
lv_obj_t* config_diagnostics;
bool rebuild_config = false;
std::array<lv_obj_t*, 3> navigation_controls;
bool sd_ready = false, map_ready = false;
bool maintenance_requested = false, server_ready = false, stop_failed = false;
lv_obj_t* maintenance_panel = nullptr;
lv_obj_t* maintenance_info = nullptr;

lv_obj_t* popup = nullptr;
lv_obj_t* popup_panel = nullptr;
lv_obj_t* popup_title = nullptr;
lv_obj_t* popup_text = nullptr;
meshmon::NodeId selected_marker = 0;
meshmon::Point tap_point{};
uint32_t popup_updated_s = 0;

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
    // Let an active settlement package update the overview even on cards
    // that still have a legacy regional map at the root.
    const char* paths[]{packaged, sd_maintenance::maps_regional_map, sd_maintenance::regional_map, packaged};
    bool tried_packaged_urban = false;
    for (size_t i = 0; i < std::size(paths); ++i) {
        const auto* path = paths[i];
        if (!*path || (i == 3 && tried_packaged_urban)) continue;
        try {
            sd_maintenance::recover_map(path);
            std::ifstream file(path, std::ios::binary);
            if (!file) continue;
            meshmon::MapData::Size size{};
            if (!meshmon::MapData::validate(file, size)) {
                ESP_LOGW(tag, "Invalid regional map: %s", path);
                continue;
            }
            if (i == 0) {
                if (!size.urban_offset) continue;
                tried_packaged_urban = true;
            }
            meshmon::MapData next_map;
            StripMap next_strip;
            if (!next_strip.load_region(file, path, size, next_map)) continue;
            map = std::move(next_map);
            strip_map = std::move(next_strip);
            urban_map.release();
            std::snprintf(regional_map_path, sizeof regional_map_path, "%s", path);
            ESP_LOGI(tag, "Loaded %s: %zu places (%s)", path, map.places.size(),
                     map.urban_offset ? "URB1" : "LPM2 without URB1");
            return true;
        } catch (const std::bad_alloc&) {
            ESP_LOGW(tag, "Regional map allocation failed: %s", path);
        }
    }
    return false;
}

std::optional<Marker> visible_marker(meshmon::NodeId id) {
    const auto location = registry.location(id);
    if (!location) return {};
    const auto point = view.screen(meshmon::web_mercator(*location));
    constexpr int margin = 6;
    if (point.x < -margin || point.y < -margin || point.x > width + margin || point.y > height + margin) return {};
    return Marker{id, int16_t(std::lround(point.x)), int16_t(std::lround(point.y)), registry.role(id)};
}

template<class Visit>
void for_visible_marker(Visit visit) {
    if (markers_cached) {
        for (const auto& marker : markers) visit(marker);
    } else {
        for (size_t i = 1; i <= registry.size(); ++i) {
            if (const auto marker = visible_marker(meshmon::NodeId(i))) visit(*marker);
        }
    }
}

void refresh_markers(bool reproject = false) {
    static uint64_t revision = 0;
    if (active_view != View::Map || (!reproject && revision == registry.revision())) return;
    revision = registry.revision();

    size_t count = 0;
    for (size_t i = 1; i <= registry.size(); ++i) count += visible_marker(meshmon::NodeId(i)).has_value();
    if (reproject && count * 2 < markers.capacity()) std::vector<Marker>().swap(markers);
    if (count > markers.capacity()) {
        try {
            if (node_refresh::can_grow(count * sizeof(Marker))) markers.reserve(count);
        } catch (const std::bad_alloc&) {}
    }
    if (count > markers.capacity()) {
        if (markers_cached) ESP_LOGW(tag, "Node marker cache unavailable; projecting visible nodes during draw");
        std::vector<Marker>().swap(markers);
        markers_cached = false;
        if (!reproject) traffic_view.navigate(view);
        return;
    }

    const bool previously_cached = markers_cached;
    const auto previous_count = markers.size();
    if (count > previous_count) markers.resize(count);
    size_t at = 0;
    for (size_t i = 1; i <= registry.size(); ++i) {
        const auto marker = visible_marker(meshmon::NodeId(i));
        if (!marker) continue;
        if (!reproject && !(markers[at] == *marker)) {
            if (at < previous_count) traffic_view.damage_marker(markers[at].point());
            traffic_view.damage_marker(marker->point());
        }
        markers[at++] = *marker;
    }
    if (!reproject) {
        for (size_t i = count; i < previous_count; ++i) traffic_view.damage_marker(markers[i].point());
        if (!previously_cached) traffic_view.navigate(view);
    }
    markers.resize(count);
    markers_cached = true;
}

void record_activity(meshmon::NodeId node, int64_t time_ms, const meshmon::Signal* signal) {
    if (!registry.location(node)) return;
    registry.record_activity(node, uint32_t(time_ms / 1000) + 1,
                             signal ? &signal->rssi : nullptr, signal ? &signal->snr : nullptr);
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

void open_node(meshmon::Point point);
void show_configuration();

void drag_map(lv_event_t* event) {
    if (!map_ready) return;
    auto* input = lv_indev_active();
    if (!input) return;
    static lv_point_t last{};
    static bool tracking = false, dragging = false;
    const auto code = lv_event_get_code(event);
    lv_point_t point{};
    lv_indev_get_point(input, &point);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        const bool tap = code == LV_EVENT_RELEASED && tracking && !dragging &&
                         std::abs(point.x - last.x) + std::abs(point.y - last.y) < 5;
        tracking = false;
        if (tap && !view_pending && !traffic_view.navigating()) open_node({double(point.x), double(point.y)});
        return;
    }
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
    auto* button = button_with_label(terrain, 34, 32, text, &lv_font_montserrat_16);
    lv_obj_set_pos(button, width - 42, 43 + row * 36);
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
                requested_view = view_settings::home();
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
}

void set_label(lv_obj_t* label, const char* text) {
    if (std::strcmp(lv_label_get_text(label), text) != 0) lv_label_set_text(label, text);
}

void update_startup_status(live::Status current, int64_t now) {
    if (!startup_status) return;
    if (live::mqtt_online() || now >= startup_until) {
        lv_obj_delete(startup_status);
        startup_status = nullptr;
        return;
    }
    char text[64];
    std::snprintf(text, sizeof text, "LPI   %s   %s", current.wifi, current.mqtt);
    set_label(startup_status, text);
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
    if (report_settlements && settlements_painted && active_view == View::Map && !traffic_view.navigating()) {
        DIAG_LOG("Settlements rendered: polygons=%zu/%zu dots=%zu/%zu",
                 settlements_drawn.polygons.count(), urban_map.polygon_count(),
                 settlements_drawn.dots.count(), urban_map.dot_count());
        report_settlements = false;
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
                 status.malformed, status.interrupted, status.queue_peak, stats.rejected, registry.size());
        DIAG_LOG("Traffic detail: links=%" PRIu64 " route_claim_drops=%" PRIu64 " route_delivered_drops=%" PRIu64
                 " redraws=%" PRIu32 " avg_us=%" PRIu32 " max_us=%" PRIu32 " map_px=%" PRIu32,
                 stats.links, stats.route_claim_drops, stats.route_delivered_drops, batches, batches ? sum_us / batches : 0, max_us, map_pixels_sent);
        DIAG_LOG("Monitor: frame_rejections=%" PRIu64 " event_evictions=%" PRIu64
                 " visual_rejections=%" PRIu32 " sd_errors=%" PRIu32 " main_stack_unused_min=%u B",
                 stats.frame_capacity_drops, stats.event_evictions, traffic_view.capacity_drops(), history::failures(),
                 unsigned(uxTaskGetStackHighWaterMark(nullptr)));
        DIAG_LOG("Visual capacity: trace_rejections=%" PRIu32 " animation_rejections=%" PRIu32,
                 traffic_view.trace_rejections(), traffic_view.animation_rejections());
        DIAG_LOG("Route excluded: hop_limit=%" PRIu64 " unknown_endpoint=%" PRIu64 " missing_position=%" PRIu64,
                 stats.hop_capacity_drops, stats.route_unknown_endpoint, stats.route_missing_position);
        memory("live traffic", true);
        batches = sum_us = max_us = map_pixels_sent = 0;
    }
}

const char* map_credit() {
    if (const auto* detail = details.data()) {
        return detail->urban_offset || map.urban_offset ?
            "© OpenStreetMap contributors · SCB" : "© OpenStreetMap contributors";
    }
    return map.urban_offset ? "Made with Natural Earth · SCB" : "Made with Natural Earth";
}

bool label_overlaps(const lv_area_t& a, const lv_area_t& b, int pad = 0) {
    return a.x1 <= b.x2 + pad && b.x1 <= a.x2 + pad &&
           a.y1 <= b.y2 + pad && b.y1 <= a.y2 + pad;
}

void project_map() {
    place_label_count = 0;
    settlements_drawn = {};
    settlements_painted = false;
    report_settlements = diagnostics::enabled();
    if (!urban_map.covers(view)) urban_map.release();
    if (!detail_restore_at) details.select(view, map, urban_map);
    const auto* detail = details.data();
    if (!detail) {
        if (map.places.empty() && map.place_count) {
            try {
                std::ifstream file(regional_map_path, std::ios::binary);
                if (!map.load_places(file)) ESP_LOGW(tag, "Regional labels could not be read: %s", regional_map_path);
            } catch (const std::bad_alloc&) {
                ESP_LOGW(tag, "Regional labels allocation failed: %s", regional_map_path);
            }
        }
        strip_map.project(view);
    }
    const auto& current = detail ? *detail : map;
    const size_t existing = urban_map.runs().capacity() * sizeof(meshmon::UrbanMap::Run);
    const size_t free = heap_caps_get_free_size(internal) + existing;
    const size_t largest = heap_caps_get_largest_free_block(internal);
    constexpr size_t reserve = 16 * 1024, budget = 6 * 1024;
    const auto available = std::min({budget, free > reserve ? free - reserve : 0,
                                     std::max(existing, largest > 512 ? largest - 512 : 0)});
    const bool formerly_reduced = urban_map.reduced();
    const char* urban_path = detail && detail->urban_offset ? details.path() : regional_map_path;
    const auto project_settlements = [&](const char* path, const meshmon::MapData& source) {
        const char* failure = nullptr;
        if (urban_map.project(path, source, view, available / sizeof(meshmon::UrbanMap::Run), &failure)) return true;
        ESP_LOGW(tag, "Settlement layer failed: %s offset=%ld stage=%s", path, long(source.urban_offset), failure);
        return false;
    };
    try {
        if (detail && detail->urban_offset) {
            if (!project_settlements(urban_path, *detail)) {
                urban_path = regional_map_path;
                project_settlements(urban_path, map);
            }
        } else {
            project_settlements(urban_path, map);
        }
    } catch (const std::bad_alloc&) {
        urban_map.release();
        ESP_LOGW(tag, "Settlement layer allocation failed: %s free=%zu largest=%zu", urban_path,
                 heap_caps_get_free_size(internal), heap_caps_get_largest_free_block(internal));
    }
    if (urban_map.reduced() && !formerly_reduced) ESP_LOGW(tag, "Settlement layer limited by heap or run budget");
    DIAG_LOG("Settlements loaded: %s areas=%zu polygons=%zu dots=%zu runs=%zu cache=%zu B",
             urban_path, urban_map.source_count(), urban_map.polygon_count(), urban_map.dot_count(),
             urban_map.runs().size(), urban_map.runs().capacity() * sizeof(meshmon::UrbanMap::Run));
    constexpr lv_area_t buttons{435, 41, 474, 149};
    constexpr lv_area_t menu_button{403, 2, 478, 38};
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
            const std::array offsets = place.urban
                ? std::array{lv_point_t{x - size.x / 2, y + 4}, lv_point_t{x - size.x / 2, y - size.y - 4},
                             lv_point_t{x + 4, y - size.y / 2}, lv_point_t{x - size.x - 4, y - size.y / 2}}
                : std::array{lv_point_t{x + 4, y - 8}, lv_point_t{x - size.x - 4, y - 8},
                             lv_point_t{x - size.x / 2, y + 5}, lv_point_t{x - size.x / 2, y - size.y - 5}};
            for (const auto anchor : offsets) {
                const lv_area_t bounds{anchor.x, anchor.y, anchor.x + size.x - 1, anchor.y + size.y - 1};
                if (bounds.x1 < 0 || bounds.x2 >= width ||
                    bounds.y1 < 0 || bounds.y2 >= meshmon::Viewport::height ||
                    label_overlaps(bounds, buttons, 2) || label_overlaps(bounds, menu_button, 2) ||
                    label_overlaps(bounds, credit, 2)) continue;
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
    label.color = lv_color_hex(ui_palette().label);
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
    for (size_t i = 0; i < 3; ++i) {
        if (map_ready) lv_obj_remove_flag(navigation_controls[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(navigation_controls[i], LV_OBJ_FLAG_HIDDEN);
    }
}

void create_main_root() {
    main_root = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(main_root);
    lv_obj_remove_flag(main_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(main_root, width, height);
    lv_obj_set_style_bg_opa(main_root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(main_root, lv_color_hex(ui_palette().panel), 0);
}

bool prepare_overlay(const char* stage) {
    memory(stage);
    if (active_view == View::Map && details.data() &&
        (heap_caps_get_free_size(internal) < 14 * 1024 || heap_caps_get_largest_free_block(internal) < 4096)) {
        // Keep the viewport, and make the optional detail cache available to LVGL.
        // Re-select the detail sheet after the overlay closes.
        detail_restore_at = esp_timer_get_time() + 8'000'000;
        place_label_count = 0;
        details.release();
        project_map();
        update_map_display(map_credit());
        navigation_started_us = esp_timer_get_time();
        traffic_view.navigate(view);
        memory("detail released for overlay");
    }
    if (heap_caps_get_free_size(internal) >= 6 * 1024 && heap_caps_get_largest_free_block(internal) >= 2048) return true;
    ESP_LOGW(tag, "%s: insufficient heap for overlay, free=%zu largest=%zu", stage,
             heap_caps_get_free_size(internal), heap_caps_get_largest_free_block(internal));
    return false;
}

void add_main_navigation() {
    monitor_ui::navigation(main_root, active_view, [](View next) { requested_main = next; },
                           [] { return prepare_overlay("before menu"); });
}

void show(const char* map_status, bool first = true) {
    auto* screen = main_root;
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
        const bool dark = view_settings::dark();
        (details.data() ? details.raster() : strip_map).draw(layer, dark ? meshmon::dark_base_map : meshmon::light_base_map,
                                                            urban_map, report_settlements ? &settlements_drawn : nullptr);
        settlements_painted = true;
        measured.geometry_us += esp_timer_get_time() - geometry_start;
        traffic_view.draw_links(layer, dark);
        for_visible_marker([&](const Marker& marker) {
            meshmon::draw_map_node(layer, marker.point(), marker.role, dark ? meshmon::dark_nodes : meshmon::light_nodes);
        });
        traffic_view.draw_pulses(layer, dark);
        draw_places(layer);
    }, LV_EVENT_DRAW_MAIN, nullptr);
    navigation_buttons(terrain);
    attribution = lv_label_create(screen);
    lv_obj_set_style_text_color(attribution, lv_color_hex(ui_palette().text), 0);
    lv_obj_set_style_text_font(attribution, &map_text, 0);
    update_map_display(map_status);

    add_main_navigation();
    if (first) {
        startup_until = esp_timer_get_time() / 1000 + 25'000;
        startup_status = lv_label_create(screen);
        lv_obj_set_size(startup_status, width, 32);
        lv_obj_set_pos(startup_status, 0, height - 32);
        lv_obj_set_style_bg_opa(startup_status, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(startup_status, lv_color_hex(ui_palette().panel), 0);
        lv_obj_set_style_text_color(startup_status, lv_color_hex(ui_palette().text), 0);
        lv_obj_set_style_text_font(startup_status, &map_text_14, 0);
        lv_obj_set_style_pad_top(startup_status, 7, 0);
        lv_obj_set_style_pad_left(startup_status, 8, 0);
        lv_label_set_text_static(startup_status, "LPI   Startar WiFi");
        lv_refr_now(nullptr);
        ESP_ERROR_CHECK(gpio_set_level(lcd_bl, 1));
        memory("first frame");
        log_lcd_clock();
    }
    map_pixels_sent = 0;
}

void close_popup() {
    if (!popup) return;
    auto* overlay = popup;
    popup = popup_panel = popup_title = popup_text = nullptr;
    selected_marker = 0;
    popup_updated_s = 0;
    lv_obj_delete(overlay);
    memory("map panel closed");
}

void switch_main_view() {
    if (active_view == requested_main && !rebuild_config) return;
    const auto started = esp_timer_get_time();
    rebuild_config = false;
    close_popup();
    monitor_ui::close();
    traffic_view.detach();
    lv_obj_delete(main_root);
    startup_status = config_status = config_diagnostics = nullptr;
    if (active_view == View::Map) {
        // Keep the latest requested viewport, even if a redraw is still in flight.
        if (view_pending) view = requested_view;
        view_pending = false;
        place_label_count = 0;
        details.release();
        urban_map.release();
        std::vector<Marker>().swap(markers);
        markers_cached = false;
    }
    active_view = requested_main;
    create_main_root();
    if (active_view == View::Map) {
        if (map_ready) project_map();
        show(map_ready ? map_credit() : "Could not read lpi.lpm", false);
        refresh_markers(true);
        if (map_ready) traffic_view.navigate(view, false); // LVGL invalidates the newly created view.
    } else {
        if (active_view == View::Config) show_configuration();
        else monitor_ui::open(main_root, active_view);
        add_main_navigation();
    }
    DIAG_LOG("Main view index=%u switch_us=%" PRId64, unsigned(active_view), esp_timer_get_time() - started);
    memory("main view");
}

void style_popup() {
    const auto& colors = ui_palette();
    lv_obj_set_style_bg_color(popup_panel, lv_color_hex(colors.panel), 0);
    lv_obj_set_style_border_color(popup_panel, lv_color_hex(colors.border), 0);
    for (uint32_t i = 0; i < lv_obj_get_child_count(popup_panel); ++i) {
        auto* child = lv_obj_get_child(popup_panel, i);
        if (lv_obj_check_type(child, &lv_button_class)) style_button(child);
        else lv_obj_set_style_text_color(child, lv_color_hex(colors.text), 0);
    }
}

bool create_popup(const char* title, int panel_height) {
    if (popup || maintenance_panel) return false;
    if (!prepare_overlay("before node panel")) return false;
    popup = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(popup);
    lv_obj_remove_flag(popup, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(popup, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(popup, width, meshmon::Viewport::height);
    lv_obj_add_event_cb(popup, [](lv_event_t* event) {
        if (lv_event_get_target(event) == lv_event_get_current_target(event)) close_popup();
    }, LV_EVENT_CLICKED, nullptr);
    popup_panel = lv_obj_create(popup);
    lv_obj_remove_style_all(popup_panel);
    lv_obj_remove_flag(popup_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(popup_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(popup_panel, 394, panel_height);
    lv_obj_center(popup_panel);
    lv_obj_set_style_bg_opa(popup_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(popup_panel, 6, 0);
    lv_obj_set_style_border_width(popup_panel, 1, 0);

    popup_title = lv_label_create(popup_panel);
    lv_obj_set_style_text_font(popup_title, &map_text_14, 0);
    lv_obj_set_width(popup_title, 364);
    lv_label_set_long_mode(popup_title, LV_LABEL_LONG_DOT);
    lv_obj_set_pos(popup_title, 14, 12);
    lv_label_set_text_static(popup_title, title);
    popup_text = lv_label_create(popup_panel);
    lv_obj_set_style_text_font(popup_text, &map_text_14, 0);
    lv_obj_set_width(popup_text, 364);
    lv_obj_set_pos(popup_text, 14, 39);
    auto* close = button_with_label(popup_panel, 94, 34, "Stäng");
    lv_obj_set_pos(close, 284, panel_height - 45);
    lv_obj_add_event_cb(close, [](lv_event_t*) { close_popup(); }, LV_EVENT_CLICKED, nullptr);
    style_popup();
    return true;
}

struct Nearby {
    meshmon::NodeId node = 0;
    size_t count = 0;
};

Nearby nearby_marker(meshmon::NodeId after = 0) {
    Nearby result;
    const auto distance = [](const Marker& marker) {
        const auto dx = marker.x - tap_point.x, dy = marker.y - tap_point.y;
        return dx * dx + dy * dy;
    };
    const auto before = [&](const Marker& a, const Marker& b) {
        const auto da = distance(a), db = distance(b);
        return da < db || (da == db && a.node < b.node);
    };
    const auto current = visible_marker(after);
    Marker first, next;
    for_visible_marker([&](const Marker& marker) {
        if (marker.x < 0 || marker.x >= width || marker.y < 0 || marker.y >= height || distance(marker) > 18 * 18) return;
        ++result.count;
        if (!first.node || before(marker, first)) first = marker;
        if (current && before(*current, marker) && (!next.node || before(marker, next))) next = marker;
    });
    result.node = next.node ? next.node : first.node;
    return result;
}

void format_age(char (&text)[32], uint32_t seconds) {
    const auto amount = seconds < 60 ? seconds : seconds < 3600 ? seconds / 60 : seconds < 86400 ? seconds / 3600 : seconds / 86400;
    const char* unit = seconds < 60 ? "s" : seconds < 3600 ? "min" : seconds < 86400 ? "h" : "d";
    std::snprintf(text, sizeof text, "%" PRIu32 " %s sedan", amount, unit);
}

void update_node_popup(uint32_t now_s) {
    if (!selected_marker || popup_updated_s == now_s) return;
    popup_updated_s = now_s;
    const auto& state = registry.activity(selected_marker);
    const auto location = registry.location(selected_marker);
    const auto advert_time = registry.advert_time(selected_marker);
    const auto key = registry.key(selected_marker);
    if (key.empty()) return;
    constexpr const char* roles[]{"Okänd", "Companion", "Repeater", "Room", "Sensor"};
    char position[50] = "okänd", activity[32] = "okänd", reception[32] = "okänd";
    char rssi[20] = "okänd", snr[20] = "okänd";
    if (location) std::snprintf(position, sizeof position, "%.5f, %.5f", location->lat, location->lon);
    const auto utc = std::time(nullptr);
    const bool advert = !state.activity_s && advert_time >= 1577836800 && utc >= advert_time;
    if (state.activity_s) format_age(activity, now_s - std::min(now_s, state.activity_s));
    else if (advert) format_age(activity, static_cast<uint32_t>(utc - advert_time));
    if (state.signal_s) format_age(reception, now_s - std::min(now_s, state.signal_s));
    if (state.rssi != meshmon::Signal::unknown) std::snprintf(rssi, sizeof rssi, "%.1f dBm", state.rssi / 10.0);
    if (state.snr != meshmon::Signal::unknown) std::snprintf(snr, sizeof snr, "%.1f dB", state.snr / 10.0);
    char content[320];
    std::snprintf(content, sizeof content,
                  "%s\nPosition: %s\n%s: %s\nPublik nyckel\n%.32s\n%.32s\nMottagning på noden: %s\nRSSI %s    SNR %s",
                  roles[static_cast<size_t>(registry.role(selected_marker))], position, advert ? "Senaste ADVERT" : "Aktivitet",
                  activity, key.c_str(), key.c_str() + 32, reception, rssi, snr);
    const auto name = registry.name(selected_marker);
    const auto title = name.empty() ? std::string_view("Namnlös nod") : name;
    if (lv_label_get_text(popup_title) != title) {
        lv_label_set_text_fmt(popup_title, "%.*s", int(title.size()), title.data());
    }
    if (std::strcmp(lv_label_get_text(popup_text), content)) lv_label_set_text(popup_text, content);
}

void open_node(meshmon::Point point) {
    tap_point = point;
    const auto hit = nearby_marker();
    if (!hit.node || !create_popup("Nod", 244)) return;
    selected_marker = hit.node;
    if (hit.count > 1) {
        auto* next = button_with_label(popup_panel, 105, 34, "Nästa nod");
        lv_obj_set_pos(next, 14, 199);
        lv_obj_add_event_cb(next, [](lv_event_t*) {
            if (const auto node = nearby_marker(selected_marker).node) selected_marker = node;
            popup_updated_s = 0;
        }, LV_EVENT_CLICKED, nullptr);
    }
    update_node_popup(static_cast<uint32_t>(esp_timer_get_time() / 1'000'000) + 1);
    memory("node panel open");
}

void show_configuration() {
    auto add_label = [](const char* text, int x, int y, const lv_font_t* font) {
        auto* label = lv_label_create(main_root);
        lv_obj_set_pos(label, x, y);
        lv_obj_set_width(label, width - x - 8);
        lv_obj_set_style_text_color(label, lv_color_hex(ui_palette().text), 0);
        lv_obj_set_style_text_font(label, font, 0);
        lv_label_set_text_static(label, text);
        return label;
    };
    auto add = [](const char* text, int x, int y, int w, lv_event_cb_t action, lv_obj_t* note) {
        auto* control = button_with_label(main_root, w, 38, text);
        lv_obj_set_pos(control, x, y);
        lv_obj_add_event_cb(control, action, LV_EVENT_CLICKED, note);
        return control;
    };
    config_status = add_label("", 10, 48, &map_text_14);
    auto* note = add_label("", 10, 246, &map_text_14);
    add(view_settings::dark() ? "Tema: Mörkt" : "Tema: Ljust", 10, 101, 218, [](lv_event_t* ev) {
        if (view_settings::save_theme(!view_settings::dark())) rebuild_config = true;
        else lv_label_set_text_static(static_cast<lv_obj_t*>(lv_event_get_user_data(ev)), "Kunde inte spara temat");
    }, note);
    auto* diag = add("Diagnostik", 242, 101, 228, [](lv_event_t* ev) {
        if (!diagnostics::save(!diagnostics::enabled()))
            lv_label_set_text_static(static_cast<lv_obj_t*>(lv_event_get_user_data(ev)), "Kunde inte spara diagnostikläget");
    }, note);
    config_diagnostics = lv_obj_get_child(diag, 0);
    add("Spara utsnitt som hem", 10, 150, 218, [](lv_event_t* ev) {
        lv_label_set_text_static(static_cast<lv_obj_t*>(lv_event_get_user_data(ev)),
                                 view_settings::save_home(view) ? "Hemposition sparad" : "Sparning misslyckades");
    }, note);
    add("Återställ hemposition", 242, 150, 228, [](lv_event_t* ev) {
        if (view_settings::reset_home()) {
            view = requested_view = view_settings::home();
            lv_label_set_text_static(static_cast<lv_obj_t*>(lv_event_get_user_data(ev)), "Regional hemposition återställd");
        } else lv_label_set_text_static(static_cast<lv_obj_t*>(lv_event_get_user_data(ev)), "Återställning misslyckades");
    }, note);
    auto* sd = add("SD-underhåll och kartuppladdning", 10, 199, 460, [](lv_event_t*) {
        maintenance_requested = true;
    }, nullptr);
    if (!sd_ready) lv_obj_add_state(sd, LV_STATE_DISABLED);
}

void update_configuration(live::Status status) {
    char text[144];
    std::snprintf(text, sizeof text, "LPI   %s   %s%s\n%s   %s   %s", status.wifi, status.mqtt,
                  live::tls_ready() ? "" : "   Tid ej synkad",
                  sd_ready ? "SD OK" : "SD saknas", map_ready ? "Karta OK" : "Kartfel",
                  !registry.size() ? "Nodregister tomt" : "Nodregister OK");
    set_label(config_status, text);
    set_label(config_diagnostics, diagnostics::enabled() ? "Diagnostik: På" : "Diagnostik: Av");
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
    lv_obj_set_style_bg_color(maintenance_panel, lv_color_hex(ui_palette().panel), 0);
    auto* title = lv_label_create(maintenance_panel);
    lv_label_set_text_static(title, "SD-underhåll");
    lv_obj_set_style_text_font(title, &map_text_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(ui_palette().text), 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -55);
    maintenance_info = lv_label_create(maintenance_panel);
    lv_label_set_text_static(maintenance_info, "Startar...");
    lv_obj_set_style_text_font(maintenance_info, &map_text_14, 0);
    lv_obj_set_style_text_color(maintenance_info, lv_color_hex(ui_palette().text), 0);
    lv_obj_center(maintenance_info);
    auto* close = button_with_label(maintenance_panel, 110, 42, "Avsluta");
    lv_obj_align(close, LV_ALIGN_CENTER, 0, 60);
    lv_obj_add_event_cb(close, [](lv_event_t*) { maintenance_requested = true; }, LV_EVENT_CLICKED, nullptr);
    lv_refr_now(nullptr);

    summary.interrupt();
    live::pause_mqtt(true);
    drain_live();
    history::flush_due(esp_timer_get_time() / 1000, true);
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
        urban_map.release();
        if (load_map()) {
            map_ready = true;
        } else {
            ESP_LOGW(tag, "SD reload failed; keeping the regional fallback");
        }
        if (map_ready && active_view == View::Map) {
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
    summary.interrupt();
    live::pause_mqtt(true);
    drain_live();
    history::flush_due(esp_timer_get_time() / 1000, true);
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
        urban_map.release();
        detail_released = true;
        memory("detail released for HTTPS");
    }
    if (map_ready && needs_heap()) {
        place_label_count = 0;
        map = {};
        strip_map = {};
        urban_map.release();
        region_released = true;
        memory("regional map released for HTTPS");
    }

    const bool updated = node_refresh::refresh(registry);
    sample_main_stack("CoreScope HTTPS and import");
    memory("CoreScope refresh finished");
    if (region_released) {
        map_ready = load_map();
        if (!map_ready) ESP_LOGW(tag, "Could not restore regional map after HTTPS");
    }
    if (active_view == View::Map && (detail_released || region_released)) {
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
    if (!detail_restore_at || popup || monitor_ui::menu_open() || traffic_view.navigating() ||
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
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    view_settings::load();
    view = requested_view = view_settings::home();
    ESP_LOGI(tag, "MeshCore Live Monitor v0.6.2 (%s)", diagnostics::enabled() ? "diagnostics" : "normal");
    memory("boot");
    init_display();
    memory("display");
    init_lvgl();
    memory("LVGL");

    const auto sd = mount_sd();
    sd_ready = sd == ESP_OK;
    init_touch(sd_ready, lcd_bl);
    sample_main_stack("display, SD and touch init");
    memory("touch");
    history::start(sd_ready);
    create_main_root();
    if (sd != ESP_OK) {
        ESP_LOGE(tag, "SD mount failed: %s", esp_err_to_name(sd));
        memory("SD failed");
        show("SD mount failed");
    } else {
        memory("SD mounted");
        const bool nodes_ready = node_refresh::load_cache(registry);
        memory(nodes_ready ? "node registry imported" : "node registry failed");
        map_ready = load_map();
        details.read_manifest();
        if (map_ready) project_map();
        memory(map_ready ? "LPM2 loaded" : "LPM2 failed");
        sample_main_stack("map and node cache");
        if (nodes_ready) {
            ESP_LOGI(tag, "Loaded %s: %zu nodes", node_refresh::cache, registry.size());
        } else {
            ESP_LOGW(tag, "Could not import %s", node_refresh::cache);
        }
        show(map_ready ? map_credit() : "Could not read lpi.lpm");
        if (map_ready && nodes_ready) memory("nodes rendered");
    }
    sample_main_stack("first frame");

    live::start();
    while (true) {
        if (!maintenance_panel) drain_live();
        lv_timer_handler();
        sample_main_stack("LVGL timer");
        if (maintenance_requested) {
            maintenance_requested = false;
            if (maintenance_panel) close_maintenance();
            else open_maintenance();
        }
        if (sd_ready && !maintenance_panel) {
            node_refresh::maintain(registry, esp_timer_get_time() - last_mqtt_ingest_us >= 1'000'000);
        }
        refresh_nodes_if_due();
        const auto status = live::poll();
        const auto utc = std::time(nullptr);
        summary.sample(utc >= 1577836800 && utc <= UINT32_MAX ? utc : 0,
                       live::mqtt_online() && sd_ready,
                       status.queue_full + status.oversized + status.malformed + status.interrupted +
                           history::failures() + static_cast<uint32_t>(traffic.stats().rejected));
        if (maintenance_panel) {
            update_maintenance_address();
            const auto now = esp_timer_get_time() / 1000;
            traffic.expire(now);
            traffic_view.advance(now);
            delay_ms(20);
            continue;
        }
        drain_live();
        switch_main_view();
        if (active_view == View::Map) {
            restore_detail_map();
            apply_navigation();
        }
        drain_live();
        const auto now = esp_timer_get_time() / 1000;
        traffic.expire(now);
        refresh_markers();
        if (active_view == View::Map) {
            update_node_popup(static_cast<uint32_t>(now / 1000) + 1);
            update_startup_status(status, now);
        } else if (active_view == View::Config) {
            update_configuration(status);
        } else {
            monitor_ui::refresh_latest_chat();
            monitor_ui::update(now, registry, summary, traffic.stats(), status, traffic_view.capacity_drops());
        }
        render_traffic(now, status);
        history::flush_due(now);
        sample_main_stack("view, render and history");
        if (traffic_view.navigating() || view_pending) vTaskDelay(1);
        else delay_ms(20);
    }
}
