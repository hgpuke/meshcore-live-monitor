#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace meshmon {
struct PublicChat {
    uint32_t sent_at = 0;
    std::array<char, 172> text{};
};
enum class ChatDecode { Ok, NotPublic, Length, Mac, Cipher, Flags, Empty, Padding };
// Writer name and body are UTF-8 plaintext from an unsigned public-channel message.
ChatDecode decode_public_chat(const uint8_t* bytes, size_t count, PublicChat& message);
const char* chat_decode_reason(ChatDecode result);
}
