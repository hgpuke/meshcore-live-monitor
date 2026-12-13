#include "node_flash.hpp"

#include <algorithm>
#include <cstring>

namespace meshmon {

std::optional<NodeSnapshot> check_node_file(FILE* file, size_t capacity) {
    uint8_t header[node_header_size];
    if (std::fseek(file, 0, SEEK_END)) return {};
    const auto length = std::ftell(file);
    if (length < long(node_header_size) || size_t(length) > capacity || std::fseek(file, 0, SEEK_SET) ||
        std::fread(header, 1, sizeof header, file) != sizeof header) return {};
    auto info = NodeSnapshot::header(header, length);
    if (!info || info->size() != size_t(length)) return {};
    uint32_t crc = 0;
    uint8_t buffer[512];
    for (size_t left = info->size() - node_header_size; left;) {
        const auto size = std::min(left, sizeof buffer);
        if (std::fread(buffer, 1, size, file) != size) return {};
        crc = node_crc(crc, buffer, size);
        left -= size;
    }
    if (crc != info->crc) return {};
    info->bytes = nullptr;
    return info;
}

bool install_node_flash(FILE* file, const NodeSnapshot& source, const NodeFlash& flash, uint8_t* sector) {
    if (flash.sector_size < node_header_size || source.size() > flash.capacity ||
        flash.capacity % flash.sector_size || std::fseek(file, 0, SEEK_SET)) return false;

    // Invalidate the header first. Later sectors can be kept if their bytes match.
    uint8_t header[node_header_size];
    for (size_t offset = 0; offset < source.size(); offset += flash.sector_size) {
        const auto size = std::min(source.size() - offset, flash.sector_size);
        if (std::fread(sector, 1, size, file) != size) return false;
        const size_t start = offset ? 0 : sizeof header;
        if (!offset) std::copy_n(sector, sizeof header, header);
        if (offset && flash.existing && !std::memcmp(sector, flash.existing + offset, size)) continue;
        if (!flash.erase(flash.device, offset, flash.sector_size)) return false;
        if (size > start) {
            // ESP32 writes are word-aligned, including the last partial sector.
            const auto aligned = (size + 3) & ~size_t(3);
            std::fill(sector + size, sector + aligned, 0xff);
            if (!flash.write(flash.device, offset + start, sector + start, aligned - start)) return false;
        }
    }
    return flash.write(flash.device, 0, header, sizeof header);
}

} // namespace meshmon
