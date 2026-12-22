#include "flash_map_image.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace {
using namespace flash_maps;

uint32_t crc32(uint32_t crc, const uint8_t* data, size_t size) {
    crc = ~crc;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
    return ~crc;
}

void put32(uint8_t* bytes, uint32_t value) {
    for (int i = 0; i < 4; ++i) bytes[i] = value >> (8 * i);
}

void checksum(std::vector<uint8_t>& bytes) {
    const auto first = crc32(0, bytes.data(), crc_offset);
    put32(bytes.data() + crc_offset, crc32(first, bytes.data() + crc_offset + 4, bytes.size() - crc_offset - 4));
}

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::vector<uint8_t> fixture() {
    constexpr std::string_view names[]{"MAP-LICENSE.txt", "library.txt", "lpi.lpm"};
    const size_t payload = header_size + std::size(names) * entry_size;
    std::vector<uint8_t> bytes(payload + 3);
    std::copy(magic.begin(), magic.end(), bytes.begin());
    put32(bytes.data() + 8, format_version);
    put32(bytes.data() + 12, std::size(names));
    put32(bytes.data() + 16, bytes.size());
    bytes[release_offset] = '1';
    for (size_t i = 0; i < std::size(names); ++i) {
        auto* entry = bytes.data() + header_size + i * entry_size;
        std::copy(names[i].begin(), names[i].end(), entry);
        put32(entry + name_size, payload + i);
        put32(entry + name_size + 4, 1);
        bytes[payload + i] = 0x61 + i;
    }
    checksum(bytes);
    return bytes;
}
} // namespace

int main(int argc, char** argv) try {
    const auto good = fixture();
    auto bytes = good;
    Image image;
    auto open = [&](const auto& source) { return image.open(source.data(), source.size(), crc32); };
    check(open(good), "valid image refused");
    const auto found = image.find("library.txt");
    check(found.data && found.size == 1 && *found.data == 'b', "incorrect map member");
    check(!image.find("missing.lpm").data, "missing file found");

    bytes.back() ^= 1;
    check(!open(bytes) && !image.find("library.txt").data, "CRC failure left image available");
    bytes = good;
    bytes.resize(bytes.size() - 1);
    check(!open(bytes), "truncated image accepted");
    bytes.assign(good.size(), 0xff);
    check(!open(bytes), "blank flash accepted");
    bytes = good;
    put32(bytes.data() + header_size + name_size + 4, UINT32_MAX);
    checksum(bytes);
    check(!open(bytes), "overflowing file size accepted");
    bytes = good;
    put32(bytes.data() + header_size + entry_size + name_size, header_size + 3 * entry_size);
    checksum(bytes);
    check(!open(bytes), "overlapping file entries accepted");
    bytes = good;
    bytes[release_offset] = '/';
    checksum(bytes);
    check(!open(bytes), "invalid release label accepted");
    if (argc > 1) {
        std::ifstream file(argv[1], std::ios::binary);
        check(bool(file), "cannot open integration image");
        bytes.assign(std::istreambuf_iterator<char>(file), {});
        check(open(bytes), "tool-generated image refused by firmware parser");
        const auto regional = image.find("lpi.lpm");
        check(regional.size > 28 && std::memcmp(regional.data, "LPM2", 4) == 0, "missing LPM2 regional map");
        check(image.find("library.txt").size > 0, "missing manifest");
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
