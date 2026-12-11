#include "detail_maps.hpp"

#include "core/json_fields.hpp"
#include "memory.hpp"
#include "sd_maintenance.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

using namespace meshmon;

namespace {
constexpr size_t max_entries = 16;

bool map_filename(std::string_view file) {
    if (file.size() < 5 || file.size() > 56 || file.substr(file.size() - 4) != ".lpm" || file == "lpi.lpm") {
        return false;
    }
    const auto stem = file.substr(0, file.size() - 4);
    return std::all_of(stem.begin(), stem.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}
} // namespace

void DetailMaps::read_manifest() {
    entries_.clear();
    eligible_ = 0;
    active_ = false;
    map_ = {};
    strip_ = {};

    for (const auto* path : {"/sdcard/maps/manifest.json", "/sdcard/manifest.json"}) {
        sd_maintenance::recover_map(path);
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file || file.tellg() > 8192) continue;
        file.seekg(0);
        const auto manifest = Json::parse(file, nullptr, false);
        const auto& maps = field(manifest, "maps");
        if (field(manifest, "version") != 1 || !maps.is_array() || maps.size() > max_entries) {
            ESP_LOGW(tag, "Invalid map manifest %s", path);
            continue;
        }
        for (const auto& item : maps) {
            const auto name = string_field(item, "file");
            const auto& bounds = field(item, "bounds");
            if (!map_filename(name) || !bounds.is_array() || bounds.size() != 4 ||
                !std::all_of(bounds.begin(), bounds.end(), [](const Json& value) { return value.is_number(); })) continue;
            const auto west = bounds[0].get<double>(), south = bounds[1].get<double>();
            const auto east = bounds[2].get<double>(), north = bounds[3].get<double>();
            const auto min = number_field(item, "min_scale"), max = number_field(item, "max_scale");
            if (!(west >= -180 && west < east && east <= 180 && south >= -85 && south < north && north <= 85 &&
                  min > 0 && min <= max && max <= Viewport::max_scale)) continue;
            const auto nw = web_mercator({north, west}), se = web_mercator({south, east});
            entries_.push_back({name, nw.x, nw.y, se.x, se.y, min, max});
        }
        // Prefer the smallest covering sheet when multiple maps match.
        std::stable_sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
            return (a.east - a.west) * (a.south - a.north) < (b.east - b.west) * (b.south - b.north);
        });
        ESP_LOGI(tag, "Detail manifest: %zu maps", entries_.size());
        return;
    }
}

void DetailMaps::select(const Viewport& view) {
    const auto nw = view.world({0, 0}), se = view.world({Viewport::width, Viewport::height});
    uint16_t eligible = 0;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const auto& entry = entries_[i];
        // Whole-viewport coverage avoids stitching two different basemaps.
        // Leave one world unit for the LPM2 header's coordinate rounding.
        if (view.scale() >= entry.min_scale && view.scale() <= entry.max_scale &&
            nw.x >= entry.west + 1 && nw.y >= entry.north + 1 &&
            se.x <= entry.east - 1 && se.y <= entry.south - 1) eligible |= 1U << i;
    }
    if (eligible == eligible_) {
        if (active_) strip_.project(view);
        return;
    }

    const bool was_active = active_;
    eligible_ = eligible;
    active_ = false;
    map_ = {};
    strip_ = {};
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (!(eligible & (1U << i))) continue;
        const auto& entry = entries_[i];
        const std::string path = "/sdcard/maps/" + entry.file;
        sd_maintenance::recover_map(path.c_str());
        std::ifstream file(path, std::ios::binary);
        MapData::Size size{};
        if (!file || !MapData::validate(file, size) || !sd_maintenance::map_fits(size)) {
            ESP_LOGW(tag, "Detail unavailable or insufficient heap: %s", path.c_str());
            continue;
        }
        file.clear();
        file.seekg(0);
        MapData next;
        if (!next.load(file) || std::abs(next.west - entry.west) > 1 || std::abs(next.north - entry.north) > 1 ||
            std::abs(next.west + next.width - entry.east) > 1 ||
            std::abs(next.north + next.height - entry.south) > 1 || !strip_.load(next, true)) {
            ESP_LOGW(tag, "Invalid detail map or manifest coverage: %s", path.c_str());
            continue;
        }
        map_ = std::move(next);
        strip_.project(view);
        active_ = true;
        ESP_LOGI(tag, "Detail map %s: %zu places", path.c_str(), map_.places.size());
        memory("detail map");
        return;
    }
    if (was_active) memory("regional fallback");
}
