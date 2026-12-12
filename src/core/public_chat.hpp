#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace meshmon {
struct PublicChat {
    uint32_t sent_at = 0;
    std::array<char, 172> text{};
};
// Writer name and body are UTF-8 plaintext from an unsigned public-channel message.
bool decode_public_chat(const uint8_t* bytes, size_t count, PublicChat& message);
}
