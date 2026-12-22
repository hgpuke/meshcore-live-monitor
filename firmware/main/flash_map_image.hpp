#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace flash_maps {
inline constexpr std::string_view magic{"MMLPMIMG"};
inline constexpr size_t header_size = 64, entry_size = 72, name_size = 64;
inline constexpr size_t crc_offset = 20, release_offset = 24, release_size = 32;
inline constexpr uint32_t format_version = 1, max_files = 4099;

inline uint32_t little32(const uint8_t* bytes) {
    return uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) | (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
}

inline std::string_view read_name(const uint8_t* bytes, size_t limit) {
    const auto* start = reinterpret_cast<const char*>(bytes);
    const auto* end = static_cast<const char*>(std::memchr(start, 0, limit));
    return end ? std::string_view(start, end - start) : std::string_view{};
}

inline bool safe_name(std::string_view name, bool allow_dot) {
    if (name.empty() || name.front() == '.') return false;
    for (char c : name) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '_' || c == '-' || (allow_dot && c == '.')) continue;
        return false;
    }
    return true;
}

struct Bytes {
    const uint8_t* data = nullptr;
    size_t size = 0;
};

inline size_t image_size(const uint8_t* header, size_t capacity) {
    if (capacity < header_size || std::memcmp(header, magic.data(), magic.size()) ||
        little32(header + 8) != format_version) return 0;
    const auto files = little32(header + 12), bytes = little32(header + 16);
    if (files < 3 || files > max_files || bytes > capacity || bytes <= header_size + files * entry_size ||
        !safe_name(read_name(header + release_offset, release_size), true)) return 0;
    return bytes;
}

class Image {
public:
    bool open(const uint8_t* bytes, size_t size, uint32_t (*crc)(uint32_t, const uint8_t*, size_t)) {
        data_ = nullptr;
        if (image_size(bytes, size) != size || size < header_size) return false;
        const auto files = little32(bytes + 12);
        size_t next = header_size + files * entry_size;
        std::string_view previous;
        for (size_t i = 0; i < files; ++i) {
            const auto* entry = bytes + header_size + i * entry_size;
            const auto name = read_name(entry, name_size);
            const auto offset = little32(entry + name_size);
            const auto length = little32(entry + name_size + 4);
            if (!safe_name(name, true) || name <= previous || offset != next || !length || length > size - next) return false;
            previous = name;
            next += length;
        }
        if (next != size) return false;
        const auto start = crc(0, bytes, crc_offset);
        const auto remainder = crc(start, bytes + crc_offset + 4, size - crc_offset - 4);
        if (remainder != little32(bytes + crc_offset)) return false;
        data_ = bytes;
        count_ = files;
        return true;
    }

    Bytes find(std::string_view name) const {
        if (!data_) return {};
        size_t first = 0, last = count_;
        while (first < last) {
            const auto mid = first + (last - first) / 2;
            const auto* entry = data_ + header_size + mid * entry_size;
            const auto key = read_name(entry, name_size);
            if (key == name) return {data_ + little32(entry + name_size), little32(entry + name_size + 4)};
            if (key < name) first = mid + 1;
            else last = mid;
        }
        return {};
    }

private:
    const uint8_t* data_ = nullptr;
    uint32_t count_ = 0;
};
} // namespace flash_maps
