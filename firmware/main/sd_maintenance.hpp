#pragma once

namespace sd_maintenance {

inline constexpr char regional_map[] = "/sdcard/lpi.lpm";
inline constexpr char maps_regional_map[] = "/sdcard/maps/lpi.lpm";

void recover_map(const char* path);
bool commit_staged_file(const char* path);
bool start();
bool stop(bool& map_changed);

} // namespace sd_maintenance
