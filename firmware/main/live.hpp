#pragma once

#include <cstdint>
#include <cstddef>

namespace meshmon { class Traffic; }

namespace live {

struct Status {
    const char* wifi;
    const char* mqtt;
    uint32_t reports;
    uint32_t dropped;
};

void start();
void pause_mqtt(bool paused);
bool ip_address(char* text, size_t capacity);
Status poll();
void drain(meshmon::Traffic& traffic);

} // namespace live
