#include "touch.hpp"
#include "board.h"
#include "memory.hpp"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <lvgl.h>

#include <algorithm>
#include <array>

namespace {
i2c_master_bus_handle_t bus;
i2c_master_dev_handle_t touch;
#if MESHMON_TOUCH_TDDI
uint8_t max_points;
#endif

enum class Sample { Error, Unchanged, Released, Pressed };

bool read_register(uint16_t reg, uint8_t* result, size_t size) {
#if MESHMON_TOUCH_TDDI
    const uint8_t address[]{uint8_t(reg >> 8), uint8_t(reg)};
#else
    const uint8_t address[]{uint8_t(reg)};
#endif
    return i2c_master_transmit_receive(touch, address, sizeof address, result, size, 15) == ESP_OK;
}

Sample read_point(int& x, int& y) {
#if MESHMON_TOUCH_TDDI
    uint8_t status;
    if (!read_register(0x0010, &status, 1)) return Sample::Error;
    if (!(status & 0x08)) return Sample::Unchanged;
    // Reading the last supported slot acknowledges the report on ST77922.
    std::array<uint8_t, 7 * 10> points;
    if (!read_register(0x0014, points.data(), 7 * max_points)) return Sample::Error;
    for (unsigned i = 0; i < max_points; ++i) {
        const auto* p = points.data() + 7 * i;
        if (!(p[0] & 0x80)) continue;
        x = ((p[0] & 0x3f) << 8) | p[1];
        y = ((p[2] & 0x3f) << 8) | p[3];
        return Sample::Pressed;
    }
    return Sample::Released;
#else
    uint8_t p[5];
    if (!read_register(0x02, p, sizeof p)) return Sample::Error;
    if (!(p[0] & 0x0f) || (p[1] >> 6) == 1) return Sample::Released;
    x = ((p[1] & 0x0f) << 8) | p[2];
    y = ((p[3] & 0x0f) << 8) | p[4];
    return Sample::Pressed;
#endif
}

void read_touch(lv_indev_t*, lv_indev_data_t* data) {
    static lv_point_t last;
    static bool pressed;
    static unsigned errors;
    int x, y;
    const auto sample = read_point(x, y);
    if (sample == Sample::Error) {
        if (++errors >= 3) pressed = false;
    } else {
        errors = 0;
        if (sample == Sample::Released) pressed = false;
        if (sample == Sample::Pressed) {
            if (board::touch_swap) std::swap(x, y);
            pressed = x < board::width && y < board::height;
            if (pressed) {
                last.x = board::touch_mirror_x ? board::width - 1 - x : x;
                last.y = board::touch_mirror_y ? board::height - 1 - y : y;
            }
        }
    }
    data->point = last;
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

esp_err_t init_controller() {
    i2c_master_bus_config_t config{};
    config.i2c_port = I2C_NUM_0;
    config.sda_io_num = static_cast<gpio_num_t>(board::touch_sda);
    config.scl_io_num = static_cast<gpio_num_t>(board::touch_scl);
    config.clk_source = I2C_CLK_SRC_DEFAULT;
    config.glitch_ignore_cnt = 7;
    config.flags.enable_internal_pullup = true;
    auto result = i2c_new_master_bus(&config, &bus);
    if (result != ESP_OK) return result;

    const auto reset = static_cast<gpio_num_t>(board::touch_reset);
    gpio_set_direction(static_cast<gpio_num_t>(board::touch_irq), GPIO_MODE_INPUT);
    gpio_set_direction(reset, GPIO_MODE_OUTPUT);
    gpio_set_level(reset, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    gpio_set_level(reset, 1);
    vTaskDelay(pdMS_TO_TICKS(100));

    i2c_device_config_t device{};
    device.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    device.device_address = board::touch_address;
    device.scl_speed_hz = board::touch_hz;
    result = i2c_master_bus_add_device(bus, &device, &touch);
    if (result != ESP_OK) return result;
#if MESHMON_TOUCH_TDDI
    for (int attempt = 0; attempt < 10; ++attempt) {
        uint8_t status;
        if (read_register(0x0001, &status, 1) && !(status & 0x0f) &&
            read_register(0x0009, &max_points, 1) && max_points > 0 && max_points <= 10) return ESP_OK;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return ESP_ERR_TIMEOUT;
#else
    uint8_t firmware;
    return read_register(0xa6, &firmware, 1) ? ESP_OK : ESP_ERR_NOT_FOUND;
#endif
}
} // namespace

void init_touch(bool) {
    const auto result = init_controller();
    auto* input = result == ESP_OK ? lv_indev_create() : nullptr;
    if (!input) {
        ESP_LOGW(tag, "Capacitive touch unavailable: %s", esp_err_to_name(result == ESP_OK ? ESP_ERR_NO_MEM : result));
        if (touch) i2c_master_bus_rm_device(touch);
        if (bus) i2c_del_master_bus(bus);
        return;
    }
    lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(input, read_touch);
    ESP_LOGI(tag, "Capacitive touch I2C address=0x%02x", board::touch_address);
}
