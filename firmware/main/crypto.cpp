#include "core/crypto.hpp"

#include <sodium/crypto_hash_sha256.h>
#include <sodium/crypto_sign_ed25519.h>

#include <algorithm>
#include <aes/esp_aes.h>
#include <sodium/crypto_auth_hmacsha256.h>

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

bool aes128_ecb_decrypt(const uint8_t* key, const uint8_t* cipher, size_t count, uint8_t* plain) {
    if (!count || count % 16) return false;
    esp_aes_context context;
    esp_aes_init(&context);
    int rc = esp_aes_setkey(&context, key, 128);
    for (size_t i = 0; !rc && i < count; i += 16) {
        rc = esp_aes_crypt_ecb(&context, ESP_AES_DECRYPT, cipher + i, plain + i);
    }
    esp_aes_free(&context);
    return rc == 0;
}

std::array<uint8_t, 2> group_mac(const uint8_t* key, const uint8_t* data, size_t count) {
    std::array<uint8_t, crypto_auth_hmacsha256_KEYBYTES> padded{};
    std::copy_n(key, 16, padded.begin());
    std::array<uint8_t, crypto_auth_hmacsha256_BYTES> mac{};
    crypto_auth_hmacsha256(mac.data(), data, count, padded.data());
    return {mac[0], mac[1]};
}
} // namespace meshmon
