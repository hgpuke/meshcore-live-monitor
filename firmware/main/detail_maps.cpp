#include "detail_maps.hpp"

#include "core/json_fields.hpp"
#include "map_library.hpp"
#include "memory.hpp"
#include "sd_maintenance.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>

using namespace meshmon;

namespace {
constexpr size_t max_entries = 16;

bool window_input_fits(const MapData::Size& size) {
    constexpr auto caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    // Raw geometry plus sorting scratch. StripMap checks exact index sizes after deduplication.
    return heap_caps_get_free_size(caps) >= size.point_refs * 8 + size.places * 128 + 12 * 1024 &&
           heap_caps_get_largest_free_block(caps) >= size.point_refs * 4 + 512;
}
} // namespace

void DetailMaps::release() {
    active_path_.clear();
    window_ = {};
    active_ = false;
    map_ = {};
    strip_ = {};
}

void DetailMaps::read_manifest() {
    release();
    entries_.clear();
    slot_ = map_library::active_slot();
    if (slot_) {
        char path[96];
        std::snprintf(path, sizeof path, "/sdcard/maps/%c/%s", slot_, map_library::manifest);
        map_library::Reader library(path);
        if (library.valid()) {
            ESP_LOGI(tag, "Detail library %c: %zu maps", slot_, library.count());
        } else {
            ESP_LOGW(tag, "Invalid map library in slot %c", slot_);
            slot_ = '\0';
        }
    }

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
            if (!map_library::map_filename(name) || !bounds.is_array() || bounds.size() != 4 ||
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

bool DetailMaps::load_sheet(const char* path, const MapWindow& bounds, const Viewport& view) {
    const auto window = [&](double margin) {
        return MapWindow{view.world({-margin, -margin}),
                         view.world({Viewport::width + margin, Viewport::height + margin})};
    };
    const auto visible = window(2);
    if (active_ && active_path_ == path && window_.contains(visible)) {
        active_scale_ = view.scale();
        strip_.project(view);
        return true;
    }
    sd_maintenance::recover_map(path);
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    active_ = false;
    map_ = {};
    strip_ = {};
    MapData::Size size{};
    // Keep a small margin so a short drag can reuse the loaded geometry.
    for (const auto& candidate : {window(16), visible}) {
        if (!MapData::validate(file, size, &candidate)) break;
        file.clear();
        file.seekg(0);
        if (!window_input_fits(size)) continue;
        MapData next;
        if (!next.load_window(file, candidate, size) || std::abs(next.west - bounds.nw.x) > 1 ||
            std::abs(next.north - bounds.nw.y) > 1 ||
            std::abs(next.west + next.width - bounds.se.x) > 1 ||
            std::abs(next.north + next.height - bounds.se.y) > 1) break;
        file.clear();
        file.seekg(0);
        StripMap next_strip;
        if (!next_strip.load(next, true)) continue;
        map_ = std::move(next);
        strip_ = std::move(next_strip);
        strip_.project(view);
        window_ = candidate;
        extent_ = bounds;
        active_scale_ = view.scale();
        if (active_path_ != path) ESP_LOGI(tag, "Detail map: %s", path);
        active_path_ = path;
        active_ = true;
        DIAG_LOG("Detail window %s: %zu refs, %zu places", path, size.point_refs, size.places);
        memory("detail map");
        return true;
    }
    ESP_LOGW(tag, "Invalid detail or insufficient heap: %s (%zu refs, %zu places)",
             path, size.point_refs, size.places);
    return false;
}

void DetailMaps::select(const Viewport& view) {
    const auto scale = view.scale();
    const auto nw = view.world({0, 0}), se = view.world({Viewport::width, Viewport::height});
    const auto covers = [&](const MapWindow& bounds) {
        // Whole-viewport coverage avoids stitching separate maps together.
        return nw.x >= bounds.nw.x + 1 && nw.y >= bounds.nw.y + 1 &&
               se.x <= bounds.se.x - 1 && se.y <= bounds.se.y - 1;
    };
    if (active_ && active_scale_ == scale && covers(extent_) &&
        window_.contains({view.world({-2, -2}), view.world({Viewport::width + 2, Viewport::height + 2})})) {
        strip_.project(view);
        return;
    }
    const bool was_active = active_;
    if (slot_ && scale >= 0.185) {
        char path[96];
        std::snprintf(path, sizeof path, "/sdcard/maps/%c/%s", slot_, map_library::manifest);
        map_library::Reader library(path);
        map_library::Sheet sheet;
        while (library.next(sheet)) {
            if (scale * 1000 < sheet.min || scale * 1000 > sheet.max) continue;
            const MapWindow bounds{{double(sheet.west), double(sheet.north)}, {double(sheet.east), double(sheet.south)}};
            if (!covers(bounds)) continue;
            std::snprintf(path, sizeof path, "/sdcard/maps/%c/%s", slot_, sheet.name);
            if (load_sheet(path, bounds, view)) return;
        }
        if (!library.complete()) ESP_LOGW(tag, "Invalid map library in slot %c", slot_);
    }
    for (const auto& entry : entries_) {
        const MapWindow bounds{{entry.west, entry.north}, {entry.east, entry.south}};
        if (scale < entry.min_scale || scale > entry.max_scale || !covers(bounds)) continue;
        const auto path = "/sdcard/maps/" + entry.file;
        if (load_sheet(path.c_str(), bounds, view)) return;
    }
    if (was_active) ESP_LOGI(tag, "Regional map");
    release();
}
