#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string_view>

namespace map_library {

inline constexpr char manifest[] = "library.txt";
inline constexpr char license[] = "MAP-LICENSE.txt";
inline constexpr char regional[] = "lpi.lpm";
inline constexpr char pointer[] = "/sdcard/maps/active.txt";
inline constexpr size_t max_manifest = 256 * 1024;
inline constexpr size_t max_map = 512 * 1024;
inline constexpr size_t max_license = 32 * 1024;

struct FileInfo {
    uint32_t size = 0, crc = 0;
};

struct Sheet {
    char name[57];
    uint32_t west, north, east, south, min, max;
    FileInfo file;
};

bool map_filename(std::string_view name);
char active_slot();
char inactive_slot();

class Reader {
public:
    explicit Reader(const char* path);
    bool next(Sheet& sheet);
    bool valid() const { return valid_; }
    bool complete();
    FileInfo license_info() const { return license_; }
    FileInfo regional_info() const { return regional_; }
    size_t count() const { return count_; }

private:
    std::ifstream input_;
    size_t count_ = 0, read_ = 0;
    bool valid_ = false;
    FileInfo license_, regional_;
};
} // namespace map_library
