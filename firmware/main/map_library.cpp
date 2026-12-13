#include "map_library.hpp"
#include "sd_maintenance.hpp"
#include "core/map.hpp"

#include <algorithm>
#include <charconv>
#include <cstring>

namespace map_library {
namespace {
std::string_view word(std::string_view& line) {
    const auto length = line.find(' ');
    const auto part = line.substr(0, length);
    line = length == line.npos ? std::string_view{} : line.substr(length + 1);
    return part;
}

bool number(std::string_view& line, uint32_t& result) {
    const auto field = word(line);
    if (field.empty()) return false;
    const auto end = field.data() + field.size();
    const auto parsed = std::from_chars(field.data(), end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}
} // namespace

bool map_filename(std::string_view file) {
    if (file.size() < 5 || file.size() > 56 || file.substr(file.size() - 4) != ".lpm" || file == "lpi.lpm") {
        return false;
    }
    const auto stem = file.substr(0, file.size() - 4);
    return std::all_of(stem.begin(), stem.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

char active_slot() {
    sd_maintenance::recover_map(pointer);
    std::ifstream file(pointer, std::ios::binary);
    const auto slot = file.get();
    return (slot == 'a' || slot == 'b') && file.get() == '\n' && file.peek() == EOF ? char(slot) : '\0';
}

char inactive_slot() { return active_slot() == 'a' ? 'b' : 'a'; }

Reader::Reader(const char* path) : input_(path, std::ios::binary | std::ios::ate) {
    if (!input_ || input_.tellg() > max_manifest) return;
    input_.seekg(0);
    char buffer[96];
    if (!input_.getline(buffer, sizeof buffer)) return;
    std::string_view line(buffer, input_.gcount() - 1);
    uint32_t count;
    valid_ = word(line) == "LPM2-LIBRARY" && word(line) == "2" && number(line, count) &&
             count > 0 && count <= 4096 && number(line, license_.size) &&
             license_.size > 0 && license_.size <= max_license && number(line, license_.crc) &&
             number(line, regional_.size) && regional_.size >= 28 && regional_.size <= max_map &&
             number(line, regional_.crc) && line.empty();
    if (valid_) count_ = count;
}

bool Reader::next(Sheet& sheet) {
    if (!valid_ || read_ == count_) return false;
    char buffer[160];
    if (!input_.getline(buffer, sizeof buffer) || input_.eof()) {
        valid_ = false;
        return false;
    }
    std::string_view line(buffer, input_.gcount() - 1);
    const auto name = word(line);
    constexpr uint32_t world = 1U << 20;
    valid_ = map_filename(name) && number(line, sheet.west) && number(line, sheet.north) &&
             number(line, sheet.east) && number(line, sheet.south) && number(line, sheet.min) &&
             number(line, sheet.max) && number(line, sheet.file.size) && number(line, sheet.file.crc) && line.empty() &&
             sheet.west < sheet.east && sheet.east <= world && sheet.east - sheet.west <= UINT16_MAX &&
             sheet.north < sheet.south && sheet.south <= world && sheet.south - sheet.north <= UINT16_MAX &&
             sheet.min >= 185 && sheet.min <= sheet.max && sheet.max <= meshmon::Viewport::max_scale * 1000 &&
             sheet.file.size >= 28 && sheet.file.size <= max_map;
    if (!valid_) return false;
    std::memcpy(sheet.name, name.data(), name.size());
    sheet.name[name.size()] = '\0';
    ++read_;
    return true;
}

bool Reader::complete() { return valid_ && read_ == count_ && input_.peek() == EOF && !input_.bad(); }
} // namespace map_library
