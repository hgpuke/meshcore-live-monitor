#include "public_chat.hpp"
#include "packet.hpp"

#include <algorithm>

namespace meshmon {
namespace {
// Well-known Public channel key from the MeshCore companion protocol.
constexpr std::array<uint8_t, 16> public_key_bytes{0x8b, 0x33, 0x87, 0xe9, 0xc5, 0xcd, 0xea, 0x6a,
                                                   0xc9, 0xe5, 0xed, 0xba, 0xa1, 0x15, 0xcd, 0x72};

bool valid_text(const uint8_t* data, const uint8_t* end) {
    while (data != end) {
        const auto first = *data++;
        if (first < 128) {
            if ((first < 32 && first != '\n' && first != '\r' && first != '\t') || first == 127) return false;
            continue;
        }
        if (first < 0xc2 || first > 0xf4) return false;
        const int width = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if (end - data < width) return false;
        if ((first == 0xe0 && data[0] < 0xa0) || (first == 0xed && data[0] >= 0xa0) ||
            (first == 0xf0 && data[0] < 0x90) || (first == 0xf4 && data[0] >= 0x90)) return false;
        for (int i = 0; i < width; ++i) if ((*data++ & 0xc0) != 0x80) return false;
    }
    return true;
}
} // namespace

bool decode_public_chat(const uint8_t* bytes, size_t count, PublicChat& message) {
    const auto wire = wire_path(bytes, count);
    if (!wire || wire->type != 5 || bytes[wire->payload_offset] != 0x11 || count - wire->payload_offset < 19) return false;
    const auto* payload = bytes + wire->payload_offset;
    const size_t cipher_size = count - wire->payload_offset - 3;
    std::array<uint8_t, 176> plain;
    if (cipher_size > plain.size() || cipher_size % 16) return false;
    const auto mac = group_mac(public_key_bytes.data(), payload + 3, cipher_size);
    if (mac[0] != payload[1] || mac[1] != payload[2] ||
        !aes128_ecb_decrypt(public_key_bytes.data(), payload + 3, cipher_size, plain.data())) return false;
    if ((plain[4] >> 2) != 0) return false;
    const auto start = plain.begin() + 5, end = plain.begin() + cipher_size;
    const auto zero = std::find(start, end, 0);
    if (zero == start || !valid_text(start, zero) || std::any_of(zero, end, [](uint8_t b) { return b != 0; })) return false;
    message = {};
    message.sent_at = uint32_t(plain[0]) | uint32_t(plain[1]) << 8 | uint32_t(plain[2]) << 16 | uint32_t(plain[3]) << 24;
    std::copy(start, zero, message.text.begin());
    return true;
}
} // namespace meshmon
