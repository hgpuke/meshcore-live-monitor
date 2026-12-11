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

bool window_input_fits(const MapData::Size& size) {
    constexpr auto caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    // Raw geometry plus sorting scratch. StripMap checks exact index sizes after deduplication.
    return heap_caps_get_free_size(caps) >= size.point_refs * 8 + size.places * 128 + 12 * 1024 &&
           heap_caps_get_largest_free_block(caps) >= size.point_refs * 4 + 512;
}
} // namespace

void DetailMaps::read_manifest() {
    entries_.clear();
    eligible_ = 0;
    window_ = {};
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
    const auto window = [&](double margin) {
        return MapWindow{view.world({-margin, -margin}),
                         view.world({Viewport::width + margin, Viewport::height + margin})};
    };
    const auto visible = window(2); // Include strokes whose centers lie just off screen.
    uint16_t eligible = 0;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const auto& entry = entries_[i];
        // Whole-viewport coverage avoids stitching two different basemaps.
        // Leave one world unit for the LPM2 header's coordinate rounding.
        if (view.scale() >= entry.min_scale && view.scale() <= entry.max_scale &&
            nw.x >= entry.west + 1 && nw.y >= entry.north + 1 &&
            se.x <= entry.east - 1 && se.y <= entry.south - 1) eligible |= 1U << i;
    }
    if (eligible == eligible_ && (!eligible || window_.contains(visible))) {
        if (active_) strip_.project(view);
        return;
    }

    const bool was_active = active_;
    eligible_ = eligible;
    active_ = false;
    window_ = visible;
    map_ = {};
    strip_ = {};
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (!(eligible & (1U << i))) continue;
        const auto& entry = entries_[i];
        const std::string path = "/sdcard/maps/" + entry.file;
        sd_maintenance::recover_map(path.c_str());
        std::ifstream file(path, std::ios::binary);
        if (!file) continue;
        MapData::Size size{};
        // Keep a small margin so a short drag can reuse the loaded geometry.
        for (const auto& candidate : {window(16), visible}) {
            if (!MapData::validate(file, size, &candidate)) break;
            file.clear();
            file.seekg(0);
            if (!window_input_fits(size)) continue;
            MapData next;
            if (!next.load_window(file, candidate, size) || std::abs(next.west - entry.west) > 1 ||
                std::abs(next.north - entry.north) > 1 || std::abs(next.west + next.width - entry.east) > 1 ||
                std::abs(next.north + next.height - entry.south) > 1) break;
            file.clear();
            file.seekg(0);
            StripMap next_strip;
            if (!next_strip.load(next, true)) continue;
            map_ = std::move(next);
            strip_ = std::move(next_strip);
            strip_.project(view);
            window_ = candidate;
            active_ = true;
            ESP_LOGI(tag, "Detail window %s: %zu refs, %zu places", path.c_str(), size.point_refs, size.places);
            memory("detail map");
            return;
        }
        ESP_LOGW(tag, "Invalid detail or insufficient heap: %s (%zu refs, %zu places)",
                 path.c_str(), size.point_refs, size.places);
    }
    if (was_active) memory("regional fallback");
}
