#include "core/crypto.hpp"

#include <sodium/crypto_hash_sha256.h>
#include <sodium/crypto_sign_ed25519.h>

#include <algorithm>

namespace meshmon {

PacketHash digest_packet(const uint8_t* bytes, size_t count) {
    std::array<uint8_t, crypto_hash_sha256_BYTES> digest{};
    crypto_hash_sha256(digest.data(), bytes, count);
    PacketHash result{};
    std::copy_n(digest.begin(), result.size(), result.begin());
    return result;
}

bool verify_advert(const uint8_t* key, const uint8_t* signature, const uint8_t* message, size_t bytes) {
    return crypto_sign_ed25519_verify_detached(signature, message, bytes, key) == 0;
}

} // namespace meshmon
