#pragma once

#include <cstddef>
#include <cstdint>

namespace display {
struct Timing {
    uint32_t spi_us = 0, wait_us = 0, prepare_us = 0;
    uint32_t transfers = 0, bytes = 0, max_block = 0, pixels = 0;
};

void init();
void illuminate();
void log_clock();
size_t navigation_rows();
void reset_timing();
Timing finish_timing();
}
