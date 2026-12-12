#pragma once

#include "diagnostics.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sdkconfig.h"

#ifdef CONFIG_SPIRAM
#error "Use the etapp 2 sdkconfig with PSRAM disabled"
#endif

inline constexpr char tag[] = "meshmon";

inline constexpr uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

#define DIAG_LOG(...) do { if (diagnostics::enabled()) ESP_LOGI(tag, __VA_ARGS__); } while (false)

inline void memory(const char* stage, bool summary = false) {
    if (!summary && !diagnostics::enabled()) return;
    ESP_LOGI(tag, "%s: psram=0 B (disabled), internal_free=%zu B, internal_largest=%zu B, internal_min=%zu B",
             stage, heap_caps_get_free_size(internal), heap_caps_get_largest_free_block(internal),
             heap_caps_get_minimum_free_size(internal));
}
