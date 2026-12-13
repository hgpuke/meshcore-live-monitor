#include "core/crypto.hpp"
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <openssl/hmac.h>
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
bool aes128_ecb_decrypt(const uint8_t* key, const uint8_t* cipher, size_t count, uint8_t* plain) {
    auto* ctx = EVP_CIPHER_CTX_new();
    int written = 0, tail = 0;
    const bool ok = ctx && EVP_DecryptInit_ex(ctx, EVP_aes_128_ecb(), nullptr, key, nullptr) == 1 &&
        EVP_CIPHER_CTX_set_padding(ctx, 0) == 1 && EVP_DecryptUpdate(ctx, plain, &written, cipher, int(count)) == 1 &&
        EVP_DecryptFinal_ex(ctx, plain + written, &tail) == 1 && size_t(written + tail) == count;
    EVP_CIPHER_CTX_free(ctx);
    return ok;
}

std::array<uint8_t, 2> group_mac(const uint8_t* key, const uint8_t* data, size_t count) {
    std::array<uint8_t, 32> mac{};
    HMAC(EVP_sha256(), key, 16, data, count, mac.data(), nullptr);
    return {mac[0], mac[1]};
}
} // namespace meshmon
