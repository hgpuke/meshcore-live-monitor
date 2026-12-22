#pragma once

#include <cstdint>
#include <string_view>
#include "driver/spi_master.h"
#include "sdkconfig.h"
#include MESHMON_BOARD_HEADER

namespace board {
inline constexpr int width = 480, height = 320;
inline constexpr std::string_view flash_size = CONFIG_ESPTOOLPY_FLASHSIZE;
static_assert((flash_mib == 16 && flash_size == "16MB") || (flash_mib == 4 && flash_size == "4MB"),
              "Flash size does not match the selected board. Use a fresh build directory.");
}
