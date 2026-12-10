#include "core/crypto.hpp"
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <algorithm>

namespace meshmon {
PacketHash digest_packet(const uint8_t* bytes, size_t count) {
    std::array<uint8_t, SHA256_DIGEST_LENGTH> digest{};
    SHA256(bytes, count, digest.data());
    PacketHash result{};
    std::copy_n(digest.begin(), result.size(), result.begin());
    return result;
}

bool verify_advert(const uint8_t* key, const uint8_t* signature, const uint8_t* message, size_t bytes) {
    EVP_PKEY* pub = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, key, 32);
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    const bool valid = pub && ctx && EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, pub) == 1 &&
        EVP_DigestVerify(ctx, signature, 64, message, bytes) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pub);
    return valid;
}
} // namespace meshmon
