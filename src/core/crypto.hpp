#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace meshmon {
using PacketHash = std::array<uint8_t, 8>;
PacketHash digest_packet(const uint8_t* bytes, size_t count);
bool verify_advert(const uint8_t* key, const uint8_t* signature, const uint8_t* message, size_t bytes);
} // namespace meshmon
