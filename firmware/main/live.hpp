#pragma once

#include <cstdint>
#include <cstddef>

namespace meshmon { class Traffic; }

namespace live {

struct Status {
    const char* wifi;
    const char* mqtt;
    uint32_t reports;
    uint32_t filtered = 0, queue_full = 0, oversized = 0, malformed = 0, interrupted = 0, queue_peak = 0;
};

void start();
void pause_mqtt(bool paused);
bool tls_ready();
bool mqtt_online();
bool ip_address(char* text, size_t capacity);
Status poll();
bool drain_one(meshmon::Traffic& traffic);

} // namespace live
