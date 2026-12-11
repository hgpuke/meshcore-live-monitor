#pragma once

#include <cstdint>

namespace meshmon { class Traffic; }

namespace live {

struct Status {
    const char* wifi;
    const char* mqtt;
    uint32_t reports;
    uint32_t dropped;
};

void start();
Status poll();
void drain(meshmon::Traffic& traffic);

} // namespace live
