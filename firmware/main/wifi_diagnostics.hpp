#pragma once

#include "esp_event.h"
#include "esp_netif.h"

namespace live::netdiag {
inline constexpr char tag[] = "netdiag";
void event(esp_netif_t* station, esp_event_base_t base, int32_t id, const void* data, uint32_t attempt);
void sample(esp_netif_t* station, const char* cause, uint32_t attempt);
void dns(esp_netif_t* station);
void poll_console(esp_netif_t* station);
}
