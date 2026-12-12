#pragma once

#include "core/map.hpp"

namespace sd_maintenance {

inline constexpr char regional_map[] = "/sdcard/lpi.lpm";
inline constexpr char maps_regional_map[] = "/sdcard/maps/lpi.lpm";

bool map_fits(const meshmon::MapData::Size& size);
void recover_map(const char* path);
bool commit_staged_file(const char* path);
bool start();
bool stop(bool& map_changed);

} // namespace sd_maintenance
