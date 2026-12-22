#include "touch.hpp"
#include "memory.hpp"
#include "board.h"
#include "core/map.hpp"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <lvgl.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstdio>

namespace {
constexpr auto calibration_path = board::touch_calibration;
constexpr int screen_width = board::width, screen_height = board::height;
constexpr int inset = 28;
constexpr int poll_ms = 20;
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

bool read_calibration() {
    auto* file = std::fopen(calibration_path, "r");
    if (!file) return false;
    Calibration c{};
    const int fields = std::fscanf(file, "%4u %4u %4u %4u %1u", &c.x0, &c.x_span,
                                   &c.y0, &c.y_span, &c.flags);
    std::fclose(file);
    if (fields != 5 || c.x_span < 500 || c.y_span < 500 ||
        c.x0 + c.x_span > 4095 || c.y0 + c.y_span > 4095 || c.flags >= 8) {
        ESP_LOGW(tag, "Invalid %s; starting calibration", calibration_path);
        return false;
    }
    calibration = c;
    return true;
}

void save_calibration() {
    if (auto* file = std::fopen(calibration_path, "w")) {
        const auto& c = calibration;
        const int written = std::fprintf(file, "%u %u %u %u %u\n", c.x0, c.x_span, c.y0, c.y_span, c.flags);
        if (std::fclose(file) == 0 && written > 0) {
            ESP_LOGI(tag, "Saved %s", calibration_path);
            return;
        }
    }
    ESP_LOGW(tag, "Could not save %s; calibration is active until reboot", calibration_path);
}

int screen_axis(int raw, int origin, int span, int pixels, bool reversed) {
    const int offset = std::clamp(raw - origin, 0, span);
    const int pixel = (offset * (pixels - 1) + span / 2) / span;
    return reversed ? pixels - 1 - pixel : pixel;
}

enum class Reading { Up, Unstable, Valid };

Reading read_raw(lv_point_t& point, bool pressed) {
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
    if (spi_device_polling_transmit(touch, &transaction) != ESP_OK) return Reading::Unstable;

    const auto adc = [](int channel) {
        const int word = (rx[channel * 3 + 1] << 8) | rx[channel * 3 + 2];
        return (word >> 3) & 0xfff;
    };
    const int threshold = pressed ? hold_z : press_z;
    const auto down = [&](int start) {
        const int pressure = 4095 + adc(start) - adc(start + 1);
        return pressure >= threshold && pressure < 4095;
    };
    const bool start_down = down(0), end_down = down(10);
    if (!start_down && !end_down) return Reading::Up;
    if (!start_down || !end_down) return Reading::Unstable;

    const auto median = [](int a, int b, int c) {
        const int low = std::min({a, b, c}), high = std::max({a, b, c});
        return high - low <= max_spread ? a + b + c - low - high : -1;
    };
    const int x = median(adc(3), adc(4), adc(5));
    const int y = median(adc(7), adc(8), adc(9));
    if (x < 0 || y < 0) return Reading::Unstable;
    point = {x, y};
    return Reading::Valid;
}

lv_point_t calibrated_point(lv_point_t raw) {
    const auto& c = calibration;
    if (c.flags & 1) std::swap(raw.x, raw.y);
    return {screen_axis(raw.x, c.x0, c.x_span, screen_width, c.flags & 2),
            screen_axis(raw.y, c.y0, c.y_span, screen_height, c.flags & 4)};
}

struct Pen {
    lv_point_t raw{};
    bool pressed = false;
    unsigned consecutive = 0;

    bool poll() {
        const auto reading = read_raw(raw, pressed);
        if (pressed) {
            // Noisy coordinates while the pen is down must not generate a release.
            consecutive = reading == Reading::Up ? consecutive + 1 : 0;
            if (consecutive >= 3) {
                pressed = false;
                consecutive = 0;
            }
        } else {
            consecutive = reading == Reading::Valid ? consecutive + 1 : 0;
            if (consecutive >= 2) {
                pressed = true;
                consecutive = 0;
            }
        }
        return reading == Reading::Valid;
    }
};

lv_point_t collect_corner(Pen& pen) {
    lv_point_t anchor{}, sum{};
    int count = 0;
    for (;;) {
        if (pen.poll() && pen.pressed) {
            const auto p = pen.raw;
            if (count && (std::abs(p.x - anchor.x) > 60 || std::abs(p.y - anchor.y) > 60)) count = 0;
            if (!count) {
                anchor = p;
                sum = {};
            }
            sum.x += p.x;
            sum.y += p.y;
            if (++count == 5) break;
        } else {
            count = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(poll_ms));
    }
    while (pen.pressed) {
        vTaskDelay(pdMS_TO_TICKS(poll_ms));
        pen.poll();
    }
    return {sum.x / count, sum.y / count};
}

bool fit_calibration(const std::array<lv_point_t, 4>& p) {
    // Points are top-left, top-right, bottom-right, bottom-left.
    const lv_point_t horizontal{p[1].x + p[2].x - p[0].x - p[3].x, p[1].y + p[2].y - p[0].y - p[3].y};
    const lv_point_t vertical{p[2].x + p[3].x - p[0].x - p[1].x, p[2].y + p[3].y - p[0].y - p[1].y};
    const bool swap = std::abs(horizontal.y) > std::abs(horizontal.x);
    const auto x = [&](size_t i) { return swap ? p[i].y : p[i].x; };
    const auto y = [&](size_t i) { return swap ? p[i].x : p[i].y; };
    const auto same_direction = [](int a, int b) {
        return std::abs(a) >= 500 && std::abs(b) >= 500 && (a < 0) == (b < 0);
    };
    if (!same_direction(x(1) - x(0), x(2) - x(3)) || !same_direction(y(3) - y(0), y(2) - y(1))) return false;
    // The existing file format represents axis-aligned calibration only.
    if (swap ? std::abs(vertical.y) >= std::abs(vertical.x) : std::abs(vertical.x) >= std::abs(vertical.y)) return false;

    Calibration c{};
    const auto fit_axis = [&](int near, int far, int pixels, unsigned reverse_flag,
                              unsigned& origin, unsigned& span) {
        const int extension = (far - near) * inset / (pixels - 1 - 2 * inset);
        const int a = std::clamp(near - extension, 0, 4095), b = std::clamp(far + extension, 0, 4095);
        origin = std::min(a, b);
        span = std::abs(b - a);
        if (b < a) c.flags |= reverse_flag;
    };
    if (swap) c.flags = 1;
    fit_axis((x(0) + x(3)) / 2, (x(1) + x(2)) / 2, screen_width, 2, c.x0, c.x_span);
    fit_axis((y(0) + y(1)) / 2, (y(2) + y(3)) / 2, screen_height, 4, c.y0, c.y_span);
    calibration = c;
    return true;
}

lv_obj_t* rectangle(lv_obj_t* parent, int width, int height, uint32_t color) {
    auto* obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(obj, width, height);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    return obj;
}

lv_obj_t* center_label(lv_obj_t* parent, const char* text) {
    auto* label = lv_label_create(parent);
    lv_label_set_text_static(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_16, 0);
    lv_obj_center(label);
    return label;
}

bool verify_calibration(Pen& pen, lv_obj_t* marker) {
    enum class Action { Check, Retry, Save };
    constexpr int y_button = 260;
    Action action = Action::Check;
    for (;;) {
        const bool previous = pen.pressed;
        const bool valid = pen.poll();
        if (pen.pressed && valid) {
            const auto point = calibrated_point(pen.raw);
            lv_obj_set_pos(marker, point.x - 12, point.y - 12);
            lv_obj_remove_flag(marker, LV_OBJ_FLAG_HIDDEN);
            lv_refr_now(nullptr);
            if (!previous) {
                if (point.y >= y_button && point.y <= y_button + 44) {
                    if (point.x >= 90 && point.x <= 219) action = Action::Retry;
                    if (point.x >= 260 && point.x <= 389) action = Action::Save;
                }
            }
        } else if (previous && !pen.pressed) {
            if (action == Action::Save) return true;
            if (action == Action::Retry) return false;
        }
        vTaskDelay(pdMS_TO_TICKS(poll_ms));
    }
}

void calibrate(gpio_num_t backlight) {
    auto* panel = rectangle(lv_screen_active(), screen_width, screen_height, 0xf4f7f8);
    auto* instructions = center_label(panel, "Tryck mitt i krysset och slapp");
    auto* marker = rectangle(panel, 25, 25, 0xf4f7f8);
    lv_obj_set_style_bg_opa(marker, LV_OPA_TRANSP, 0);
    lv_obj_center(rectangle(marker, 25, 2, 0xe65c00));
    lv_obj_center(rectangle(marker, 2, 25, 0xe65c00));

    auto* retry = rectangle(panel, 130, 44, 0xd4e5f3);
    auto* save = rectangle(panel, 130, 44, 0xc6e8d9);
    lv_obj_set_pos(retry, 90, 260);
    lv_obj_set_pos(save, 260, 260);
    center_label(retry, "Gor om");
    center_label(save, "Spara");

    constexpr std::array<lv_point_t, 4> corners{{
        {inset, inset}, {screen_width - 1 - inset, inset},
        {screen_width - 1 - inset, screen_height - 1 - inset}, {inset, screen_height - 1 - inset},
    }};
    Pen pen;
    for (;;) {
        lv_obj_add_flag(retry, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(save, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(marker, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(marker);
        lv_label_set_text_static(instructions, "Tryck mitt i krysset och slapp");
        std::array<lv_point_t, 4> points;
        for (size_t i = 0; i < corners.size(); ++i) {
            lv_obj_set_pos(marker, corners[i].x - 12, corners[i].y - 12);
            lv_refr_now(nullptr);
            ESP_ERROR_CHECK(gpio_set_level(backlight, 1));
            points[i] = collect_corner(pen);
        }
        if (!fit_calibration(points)) {
            lv_label_set_text_static(instructions, "Osakra matpunkter. Forsok igen.");
            lv_refr_now(nullptr);
            vTaskDelay(pdMS_TO_TICKS(1200));
            continue;
        }
        lv_label_set_text_static(instructions, "Prova pennan. Spara om krysset ligger ratt.");
        lv_obj_add_flag(marker, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(retry, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(save, LV_OBJ_FLAG_HIDDEN);
        lv_refr_now(nullptr);
        if (verify_calibration(pen, marker)) break;
    }
    save_calibration();
    lv_obj_delete(panel);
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
    Pen pen;
    lv_point_t last{};
    for (;;) {
        const bool previous = pen.pressed;
        const bool valid = pen.poll();
        const auto point = pen.pressed && valid ? calibrated_point(pen.raw) : last;
        const bool edge = pen.pressed != previous;
        if (edge || (pen.pressed && (last.x != point.x || last.y != point.y))) {
            enqueue({point, pen.pressed, edge});
            last = point;
        }
        vTaskDelay(pdMS_TO_TICKS(poll_ms));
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

void install_touch(spi_host_device_t host, gpio_num_t cs) {
    spi_device_interface_config_t config{};
    config.clock_speed_hz = board::touch_hz;
    config.spics_io_num = cs;
    config.queue_size = 1;
    const auto result = spi_bus_add_device(host, &config, &touch);
    if (result != ESP_OK) {
        ESP_LOGW(tag, "Touch init: %s", esp_err_to_name(result));
        return;
    }
    DIAG_LOG("Touch CS=%d SPI=2500000", cs);
}

void init_touch(bool sd_ready) {
    if (!touch) return;
    if (sd_ready && !read_calibration()) calibrate(static_cast<gpio_num_t>(board::lcd_bl));
    auto* input = lv_indev_create();
    if (!input || xTaskCreate(poll_touch, "touch", 2560, nullptr, 2, nullptr) != pdPASS) {
        ESP_LOGW(tag, "Touch input allocation failed");
        if (input) lv_indev_delete(input);
        spi_bus_remove_device(touch);
        return;
    }
    lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(input, read_touch);
    DIAG_LOG("Touch landscape calibration=%u %u %u %u %u",
             calibration.x0, calibration.x_span, calibration.y0, calibration.y_span, calibration.flags);
}
