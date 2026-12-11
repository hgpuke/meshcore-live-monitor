#include "touch.hpp"
#include "memory.hpp"
#include "core/map.hpp"

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <lvgl.h>

#include <algorithm>
#include <array>
#include <cstdio>

namespace {
constexpr char calibration_path[] = "/sdcard/touch.cal";
constexpr int screen_height = 320;
constexpr int press_z = 350, hold_z = 180, max_spread = 120;
constexpr uint8_t raw_x = 0xd0, raw_y = 0x90, z1 = 0xb0, z2 = 0xc0;

// Freenove's TFT Touch Drawing example for the 3.5/4.0-inch ST7796
// in TFT_eSPI rotation 1. Each extent is a span; flags encode swap/inversions.
struct Calibration { unsigned x0, x_span, y0, y_span, flags; };
Calibration calibration{303, 3458, 350, 3304, 7};
spi_device_handle_t touch;

struct Sample {
    lv_point_t point;
    bool pressed, edge;
};
std::array<Sample, 8> samples{};
size_t first = 0, count = 0;
portMUX_TYPE sample_lock = portMUX_INITIALIZER_UNLOCKED;

void read_calibration() {
    if (auto* file = std::fopen(calibration_path, "r")) {
        Calibration c{};
        const int fields = std::fscanf(file, "%4u %4u %4u %4u %1u", &c.x0, &c.x_span,
                                       &c.y0, &c.y_span, &c.flags);
        std::fclose(file);
        if (fields == 5 && c.x_span >= 500 && c.y_span >= 500 &&
            c.x0 + c.x_span <= 4095 && c.y0 + c.y_span <= 4095 && c.flags < 8) {
            calibration = c;
        } else {
            ESP_LOGW(tag, "Invalid %s; using Freenove touch calibration", calibration_path);
        }
    }
}

int screen_axis(int raw, int origin, int span, int pixels, bool reversed) {
    const int offset = std::clamp(raw - origin, 0, span);
    const int pixel = (offset * (pixels - 1) + span / 2) / span;
    return reversed ? pixels - 1 - pixel : pixel;
}

bool sample(lv_point_t& point, bool pressed) {
    // Read pressure before and after the position. Discard the first conversion
    // after each change of axis and take the median of the next three.
    static DMA_ATTR uint8_t tx[] = {
        z1, 0, 0, z2, 0, 0,
        raw_x, 0, 0, raw_x, 0, 0, raw_x, 0, 0, raw_x, 0, 0,
        raw_y, 0, 0, raw_y, 0, 0, raw_y, 0, 0, raw_y, 0, 0,
        z1, 0, 0, z2, 0, 0,
    };
    static DMA_ATTR uint8_t rx[sizeof tx];
    spi_transaction_t transaction{};
    transaction.length = sizeof tx * 8;
    transaction.tx_buffer = tx;
    transaction.rx_buffer = rx;
    if (spi_device_polling_transmit(touch, &transaction) != ESP_OK) return false;

    const auto adc = [](int channel) {
        const int word = (rx[channel * 3 + 1] << 8) | rx[channel * 3 + 2];
        return (word >> 3) & 0xfff;
    };
    const int threshold = pressed ? hold_z : press_z;
    for (const int first : {0, 10}) {
        const int pressure = 4095 + adc(first) - adc(first + 1);
        if (pressure < threshold || pressure >= 4095) return false;
    }
    const auto median = [](int a, int b, int c) {
        const int low = std::min({a, b, c}), high = std::max({a, b, c});
        return high - low <= max_spread ? a + b + c - low - high : -1;
    };
    int x = median(adc(3), adc(4), adc(5));
    int y = median(adc(7), adc(8), adc(9));
    if (x < 0 || y < 0) return false;
    if (calibration.flags & 1) std::swap(x, y);
    point.x = screen_axis(x, calibration.x0, calibration.x_span, meshmon::Viewport::width, calibration.flags & 2);
    point.y = screen_axis(y, calibration.y0, calibration.y_span, screen_height, calibration.flags & 4);
    return true;
}

void enqueue(Sample sample) {
    portENTER_CRITICAL(&sample_lock);
    const auto tail = (first + count + samples.size() - 1) % samples.size();
    if (count && !sample.edge && !samples[tail].edge) {
        samples[tail] = sample;
    } else {
        if (count == samples.size()) {
            first = (first + 1) % samples.size();
            --count;
        }
        samples[(first + count++) % samples.size()] = sample;
    }
    portEXIT_CRITICAL(&sample_lock);
}

void poll_touch(void*) {
    lv_point_t last{};
    bool pressed = false;
    unsigned misses = 0;
    for (;;) {
        auto point = last;
        const bool previous = pressed;
        if (sample(point, pressed)) {
            pressed = true;
            misses = 0;
        } else if (pressed && ++misses >= 2) {
            pressed = false;
        }
        const bool edge = pressed != previous;
        if (edge || (pressed && (last.x != point.x || last.y != point.y))) {
            enqueue({point, pressed, edge});
            last = point;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void read_touch(lv_indev_t*, lv_indev_data_t* data) {
    static Sample last{};
    portENTER_CRITICAL(&sample_lock);
    if (count) {
        last = samples[first];
        first = (first + 1) % samples.size();
        --count;
    }
    data->continue_reading = count != 0;
    portEXIT_CRITICAL(&sample_lock);
    data->point = last.point;
    data->state = last.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}
} // namespace

void init_touch(spi_host_device_t host, gpio_num_t cs) {
    spi_device_interface_config_t config{};
    config.clock_speed_hz = 2'500'000;
    config.spics_io_num = cs;
    config.queue_size = 1;
    const auto result = spi_bus_add_device(host, &config, &touch);
    if (result != ESP_OK) {
        ESP_LOGW(tag, "Touch init: %s", esp_err_to_name(result));
        return;
    }
    read_calibration();
    auto* input = lv_indev_create();
    if (!input || xTaskCreate(poll_touch, "touch", 2560, nullptr, 2, nullptr) != pdPASS) {
        ESP_LOGW(tag, "Touch input allocation failed");
        if (input) lv_indev_delete(input);
        spi_bus_remove_device(touch);
        return;
    }
    lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(input, read_touch);
    ESP_LOGI(tag, "Touch CS=%d SPI=2500000 landscape calibration=%u %u %u %u %u",
             cs, calibration.x0, calibration.x_span, calibration.y0, calibration.y_span, calibration.flags);
}
