#pragma once

#include "esp_err.h"

namespace board_storage {
inline constexpr char sd_root[] = "/sdcard", history_root[] = "/history";
esp_err_t mount_sd();
bool mount_state();
bool mount_history();
}
