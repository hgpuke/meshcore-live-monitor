#include "view_settings.hpp"
#include "memory.hpp"
#include "nvs.h"

#include <array>

namespace view_settings {
namespace {
constexpr char storage[] = "meshmon", home_key[] = "map_home", theme_key[] = "dark_map";
meshmon::Viewport home_view;
bool dark_theme = false;
using SavedView = std::array<double, 3>;

bool write(const char* key, const void* value, size_t size) {
    nvs_handle_t handle;
    auto result = nvs_open(storage, NVS_READWRITE, &handle);
    if (result == ESP_OK) {
        result = value ? nvs_set_blob(handle, key, value, size) : nvs_erase_key(handle, key);
        if (!value && result == ESP_ERR_NVS_NOT_FOUND) result = ESP_OK;
        if (result == ESP_OK) result = nvs_commit(handle);
        nvs_close(handle);
    }
    if (result != ESP_OK) ESP_LOGW(tag, "Map settings: %s", esp_err_to_name(result));
    return result == ESP_OK;
}
} // namespace

void load() {
    nvs_handle_t handle;
    if (nvs_open(storage, NVS_READONLY, &handle) != ESP_OK) return;
    SavedView saved{};
    size_t size = sizeof saved;
    if (nvs_get_blob(handle, home_key, &saved, &size) == ESP_OK && size == sizeof saved) {
        if (!home_view.restore({saved[0], saved[1]}, saved[2])) ESP_LOGW(tag, "Invalid saved map home");
    }
    uint8_t theme = 0;
    size = sizeof theme;
    if (nvs_get_blob(handle, theme_key, &theme, &size) == ESP_OK && size == sizeof theme) dark_theme = theme == 1;
    nvs_close(handle);
}

const meshmon::Viewport& home() { return home_view; }
bool dark() { return dark_theme; }

bool save_home(const meshmon::Viewport& view) {
    const auto center = view.center();
    const SavedView saved{center.x, center.y, view.scale()};
    if (!write(home_key, &saved, sizeof saved)) return false;
    home_view = view;
    return true;
}

bool reset_home() {
    if (!write(home_key, nullptr, 0)) return false;
    home_view.reset();
    return true;
}

bool save_theme(bool dark) {
    const uint8_t theme = dark;
    if (!write(theme_key, &theme, sizeof theme)) return false;
    dark_theme = dark;
    return true;
}
} // namespace view_settings
