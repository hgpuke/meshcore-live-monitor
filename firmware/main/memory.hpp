#pragma once

#include "diagnostics.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"

inline constexpr char tag[] = "meshmon";
inline constexpr uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
inline constexpr uint32_t external = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

#define DIAG_LOG(...) do { if (diagnostics::enabled()) ESP_LOGI(tag, __VA_ARGS__); } while (false)

inline bool has_psram() { return heap_caps_get_total_size(external) != 0; }
inline uint32_t map_heap() { return has_psram() ? external : internal; }

inline void memory(const char* stage, bool summary = false) {
    if (!summary && !diagnostics::enabled()) return;
    ESP_LOGI(tag, "%s: psram_total=%zu B psram_free=%zu B psram_largest=%zu B psram_min=%zu B "
             "internal_free=%zu B internal_largest=%zu B internal_min=%zu B",
             stage, heap_caps_get_total_size(external), heap_caps_get_free_size(external),
             heap_caps_get_largest_free_block(external), heap_caps_get_minimum_free_size(external),
             heap_caps_get_free_size(internal), heap_caps_get_largest_free_block(internal),
             heap_caps_get_minimum_free_size(internal));
}
