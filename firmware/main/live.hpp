#pragma once

#include <cstdint>

namespace live {

struct Status {
    const char* wifi;
    const char* mqtt;
    uint32_t reports;
};

void start();
Status poll();

} // namespace live
