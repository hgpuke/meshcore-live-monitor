#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace meshmon {
using PacketHash = std::array<uint8_t, 8>;
PacketHash digest_packet(const uint8_t* bytes, size_t count);
bool verify_advert(const uint8_t* key, const uint8_t* signature, const uint8_t* message, size_t bytes);
bool aes128_ecb_decrypt(const uint8_t* key, const uint8_t* cipher, size_t count, uint8_t* plain);
std::array<uint8_t, 2> group_mac(const uint8_t* key, const uint8_t* data, size_t count);
} // namespace meshmon
