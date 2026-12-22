#include "display.hpp"
#include "board.h"
#include "core/map.hpp"
#include "memory.hpp"
#include "touch.hpp"

#include "driver/gpio.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "src/draw/sw/lv_draw_sw_utils.h"
#include <lvgl.h>
#include <iterator>

#if MESHMON_LCD_LEGACY
#include "esp_clk_tree.h"
#include "soc/spi_reg.h"
#include "soc/spi_struct.h"
#elif MESHMON_LCD_QSPI
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_st77922.h"
#include "fnk0104n_panel.h"
#else
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_st7796.h"
#endif

#include <algorithm>
#include <cinttypes>
#include <initializer_list>

namespace display {
namespace {
constexpr size_t row_bytes = board::width * sizeof(uint16_t);
constexpr uint32_t dma_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
constexpr auto backlight = static_cast<gpio_num_t>(board::lcd_bl);
static_assert(LV_DRAW_BUF_STRIDE_ALIGN == 1, "LCD flush expects tightly packed RGB565 rows");
esp_lcd_panel_io_handle_t io;
SemaphoreHandle_t transfer_done;
Timing measured;
int64_t started_us, finished_us;
bool in_flight;
size_t rows_per_batch;

#if MESHMON_LCD_LEGACY
volatile uint32_t lcd_clock_reg;
#else
esp_lcd_panel_handle_t panel;
#endif
#if MESHMON_LCD_QSPI
uint16_t* rotated;

void align_window(lv_event_t* event) {
    auto* a = lv_event_get_invalidated_area(event);
    // Logical rows become physical columns. LVGL also uses this event to
    // round down band heights when it splits a large invalidation.
    a->y1 = a->y1 / board::column_alignment * board::column_alignment;
    a->y2 |= board::column_alignment - 1;
}
#elif !MESHMON_LCD_LEGACY
void align_window(lv_event_t* event) {
    auto* a = lv_event_get_invalidated_area(event);
    a->x1 &= ~1;
    a->x2 |= 1;
}
#endif

bool color_done(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t*, void*) {
#if MESHMON_LCD_LEGACY
    // Sample the clock before the resistive touch device uses the shared bus.
    lcd_clock_reg = SPI2.clock.val;
#endif
    finished_us = esp_timer_get_time();
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(transfer_done, &woken);
    return woken == pdTRUE;
}

void wait(lv_display_t*) {
    if (!in_flight) return;
    const auto start = esp_timer_get_time();
    ESP_ERROR_CHECK(xSemaphoreTake(transfer_done, pdMS_TO_TICKS(1000)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT);
    in_flight = false;
    measured.spi_us += finished_us - started_us;
    measured.wait_us += esp_timer_get_time() - start;
}

#if MESHMON_LCD_LEGACY
void command(uint8_t opcode, std::initializer_list<uint8_t> data = {}) {
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, opcode, data.begin(), data.size()));
}
void delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

void init_panel() {
    install_touch(board::lcd_host, static_cast<gpio_num_t>(board::touch_cs));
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
    command(0x36, {board::lcd_madctl}); // TFT_eSPI rotation 1 and BGR panel order.
}
#else
void init_panel() {
    esp_lcd_panel_dev_config_t config{};
    config.reset_gpio_num = static_cast<gpio_num_t>(board::lcd_reset);
    config.bits_per_pixel = 16;
#if MESHMON_LCD_QSPI
    st77922_vendor_config_t vendor{};
    vendor.flags.use_qspi_interface = true;
    vendor.init_cmds = board::panel_init;
    vendor.init_cmds_size = std::size(board::panel_init);
    config.vendor_config = &vendor;
    config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    ESP_ERROR_CHECK(esp_lcd_new_panel_st77922(io, &config, &panel));
#else
    config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR;
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7796(io, &config, &panel));
#endif
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
#if !MESHMON_LCD_QSPI
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, board::lcd_swap_xy));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, board::lcd_mirror_x, board::lcd_mirror_y));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, board::lcd_inverted));
#endif
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
}
#endif

void flush(lv_display_t*, const lv_area_t* area, uint8_t* pixels) {
    const int w = lv_area_get_width(area), h = lv_area_get_height(area);
    if (area->y1 < meshmon::Viewport::height) {
        measured.pixels += w * (std::min<int32_t>(area->y2, meshmon::Viewport::height - 1) - area->y1 + 1);
    }
    const auto prepare = esp_timer_get_time();
#if MESHMON_LCD_QSPI
    const int x = board::native_width - area->y2 - 1, y = area->x1;
    assert(x % board::column_alignment == 0 && h % board::column_alignment == 0);
    const auto* source = reinterpret_cast<const uint16_t*>(pixels);
    // Rotate and convert byte order in one pass into internal DMA memory.
    // A tile keeps adjacent source and destination pixels hot in cache.
    constexpr int tile = 16;
    for (int row = 0; row < h; row += tile) {
        for (int col = 0; col < w; col += tile) {
            for (int i = row; i < std::min(h, row + tile); ++i) {
                for (int j = col; j < std::min(w, col + tile); ++j) {
                    rotated[j * h + h - 1 - i] = __builtin_bswap16(source[i * w + j]);
                }
            }
        }
    }
#else
    lv_draw_sw_rgb565_swap(pixels, w * h);
#endif
    const auto bytes = static_cast<uint32_t>(w * h * sizeof(uint16_t));
    measured.prepare_us += esp_timer_get_time() - prepare;
    started_us = esp_timer_get_time();
#if MESHMON_LCD_LEGACY
    const auto hi = [](int coordinate) { return static_cast<uint8_t>(coordinate >> 8); };
    const auto lo = [](int coordinate) { return static_cast<uint8_t>(coordinate); };
    command(0x2a, {hi(area->x1), lo(area->x1), hi(area->x2), lo(area->x2)});
    command(0x2b, {hi(area->y1), lo(area->y1), hi(area->y2), lo(area->y2)});
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_color(io, 0x2c, pixels, bytes));
#elif MESHMON_LCD_QSPI
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, x, y, x + h, y + w, rotated));
#else
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, area->x1, area->y1, area->x2 + 1, area->y2 + 1, pixels));
#endif
    in_flight = true;
    ++measured.transfers;
    measured.bytes += bytes;
    measured.max_block = std::max(measured.max_block, bytes);
#if MESHMON_LCD_LEGACY
    wait(nullptr);
#endif
}
} // namespace

void init() {
    gpio_config_t outputs{};
    outputs.pin_bit_mask = 1ULL << backlight;
    outputs.mode = GPIO_MODE_OUTPUT;
    ESP_ERROR_CHECK(gpio_config(&outputs));
    ESP_ERROR_CHECK(gpio_set_level(backlight, !board::backlight_on));

    spi_bus_config_t bus{};
    bus.mosi_io_num = board::lcd_d0;
    bus.miso_io_num = board::lcd_d1;
    bus.sclk_io_num = board::lcd_clock;
    bus.quadwp_io_num = board::lcd_d2;
    bus.quadhd_io_num = board::lcd_d3;
    bus.data4_io_num = bus.data5_io_num = bus.data6_io_num = bus.data7_io_num = -1;
    bus.max_transfer_sz = row_bytes * board::draw_rows;
    ESP_ERROR_CHECK(spi_bus_initialize(board::lcd_host, &bus, SPI_DMA_CH_AUTO));
    transfer_done = xSemaphoreCreateBinary();
    ESP_ERROR_CHECK(transfer_done ? ESP_OK : ESP_ERR_NO_MEM);

    esp_lcd_panel_io_spi_config_t config{};
    config.cs_gpio_num = static_cast<gpio_num_t>(board::lcd_cs);
    config.dc_gpio_num = static_cast<gpio_num_t>(board::lcd_dc);
    config.pclk_hz = board::lcd_hz;
    config.trans_queue_depth = 1;
    config.on_color_trans_done = color_done;
    config.lcd_cmd_bits = MESHMON_LCD_QSPI ? 32 : 8;
    config.lcd_param_bits = 8;
    config.flags.quad_mode = MESHMON_LCD_QSPI;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(board::lcd_host, &config, &io));
    init_panel();

    lv_init();
    lv_tick_set_cb([]() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); });
    auto* lv_display = lv_display_create(board::width, board::height);
    size_t bytes = row_bytes * board::draw_rows;
    uint32_t draw_caps = dma_caps;
    void* buffers[2]{};
#if !MESHMON_LCD_LEGACY
    if (board::draw_in_psram) draw_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    for (auto& buffer : buffers) buffer = heap_caps_aligned_alloc(LV_DRAW_BUF_ALIGN, bytes, draw_caps);
#if MESHMON_LCD_QSPI
    rotated = static_cast<uint16_t*>(heap_caps_aligned_alloc(LV_DRAW_BUF_ALIGN, bytes, dma_caps));
#endif
    if (!buffers[0] || !buffers[1]
#if MESHMON_LCD_QSPI
        || !rotated
#endif
    ) {
        for (auto& buffer : buffers) { heap_caps_free(buffer); buffer = nullptr; }
#if MESHMON_LCD_QSPI
        heap_caps_free(rotated);
        rotated = nullptr;
#endif
        bytes = row_bytes * board::fallback_rows;
        draw_caps = dma_caps;
    }
#endif
    if (!buffers[0]) buffers[0] = heap_caps_aligned_alloc(LV_DRAW_BUF_ALIGN, bytes, draw_caps);
    ESP_ERROR_CHECK(lv_display && buffers[0] ? ESP_OK : ESP_ERR_NO_MEM);
#if MESHMON_LCD_QSPI
    if (!rotated) rotated = static_cast<uint16_t*>(heap_caps_aligned_alloc(LV_DRAW_BUF_ALIGN, bytes, dma_caps));
    ESP_ERROR_CHECK(rotated ? ESP_OK : ESP_ERR_NO_MEM);
#endif
#if !MESHMON_LCD_LEGACY
    lv_display_add_event_cb(lv_display, align_window, LV_EVENT_INVALIDATE_AREA, nullptr);
#endif
    lv_display_set_color_format(lv_display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(lv_display, buffers[0], buffers[1], bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(lv_display, flush);
    lv_display_set_flush_wait_cb(lv_display, wait);
    rows_per_batch = (buffers[1] ? 2 : 1) * (bytes / row_bytes);
    ESP_LOGI(tag, "LCD requested=%d Hz; RGB565 draw=%zu B x %d (%s), DMA staging=%zu B", board::lcd_hz,
             bytes, buffers[1] ? 2 : 1, draw_caps == dma_caps ? "internal" : "PSRAM", MESHMON_LCD_QSPI ? bytes : 0);
}

void illuminate() {
    wait(nullptr);
    ESP_ERROR_CHECK(gpio_set_level(backlight, board::backlight_on));
}

size_t navigation_rows() { return rows_per_batch; }

void reset_timing() { wait(nullptr); measured = {}; }
Timing finish_timing() { wait(nullptr); return measured; }

#if MESHMON_LCD_LEGACY
void log_clock() {
    uint32_t apb_hz = 0;
    ESP_ERROR_CHECK(esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_APB, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &apb_hz));
    const auto reg = lcd_clock_reg;
    const uint32_t pre = ((reg & SPI_CLKDIV_PRE_M) >> SPI_CLKDIV_PRE_S) + 1;
    const uint32_t n = ((reg & SPI_CLKCNT_N_M) >> SPI_CLKCNT_N_S) + 1;
    const uint32_t hz = (reg & SPI_CLK_EQU_SYSCLK) ? apb_hz : apb_hz / (pre * n);
    DIAG_LOG("LCD SPI actual_hz=%" PRIu32 " at DMA completion", hz);
}
#else
void log_clock() {}
#endif
} // namespace display
