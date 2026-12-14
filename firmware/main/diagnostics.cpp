#include "diagnostics.hpp"
#include "memory.hpp"

#ifdef MESHMON_WIFI_DIAGNOSTICS
#include "wifi_diagnostics.hpp"
#endif

#include "nvs.h"
#include "nvs_flash.h"

#include <atomic>

namespace diagnostics {
namespace {
constexpr char storage[] = "meshmon", key[] = "diagnostics";
std::atomic<bool> detailed{false};

void apply(bool enabled) {
    esp_log_level_set("*", enabled ? ESP_LOG_INFO : ESP_LOG_WARN);
    esp_log_level_set(tag, ESP_LOG_INFO);
#ifdef MESHMON_WIFI_DIAGNOSTICS
    esp_log_level_set(live::netdiag::tag, ESP_LOG_INFO);
#endif
    detailed = enabled;
}
}

bool enabled() { return detailed.load(std::memory_order_relaxed); }

void load() {
    const auto init = nvs_flash_init();
    nvs_handle_t handle;
    uint8_t value = 0;
    if (init == ESP_OK && nvs_open(storage, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u8(handle, key, &value);
        nvs_close(handle);
    }
    apply(value == 1);
    if (init != ESP_OK) ESP_LOGW(tag, "Diagnostics settings: %s", esp_err_to_name(init));
}

bool save(bool enabled) {
    nvs_handle_t handle;
    auto result = nvs_open(storage, NVS_READWRITE, &handle);
    if (result == ESP_OK) {
        result = nvs_set_u8(handle, key, enabled);
        if (result == ESP_OK) result = nvs_commit(handle);
        nvs_close(handle);
    }
    if (result != ESP_OK) {
        ESP_LOGW(tag, "Diagnostics settings: %s", esp_err_to_name(result));
        return false;
    }
    apply(enabled);
    ESP_LOGI(tag, "Diagnostics %s", enabled ? "enabled" : "disabled");
    return true;
}
}
