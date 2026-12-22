#include "surya/sha256.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>

#if defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#elif defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#endif

namespace surya {

using Digest = std::array<std::uint8_t, 32>;

#if defined(__APPLE__)
struct Sha256::State {
    CC_SHA256_CTX context;
    State() { CC_SHA256_Init(&context); }
    void update(const std::uint8_t* data, std::size_t size) {
        while (size) {
            const auto part = static_cast<CC_LONG>(size < 0x40000000 ? size : 0x40000000);
            CC_SHA256_Update(&context, data, part);
            data += part;
            size -= part;
        }
    }
    Digest finish() {
        Digest out;
        CC_SHA256_Final(out.data(), &context);
        return out;
    }
};
#elif defined(_WIN32)
struct Sha256::State {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    State() {
        if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0 ||
            BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) < 0)
            throw std::runtime_error("SHA-256 is unavailable");
    }
    ~State() {
        if (hash) BCryptDestroyHash(hash);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    void update(const std::uint8_t* data, std::size_t size) {
        while (size) {
            const auto part = static_cast<ULONG>(size < 0x40000000 ? size : 0x40000000);
            if (BCryptHashData(hash, const_cast<PUCHAR>(data), part, 0) < 0) throw std::runtime_error("SHA-256 failed");
            data += part;
            size -= part;
        }
    }
    Digest finish() {
        Digest out;
        if (BCryptFinishHash(hash, out.data(), static_cast<ULONG>(out.size()), 0) < 0) throw std::runtime_error("SHA-256 failed");
        return out;
    }
};
#else
struct Sha256::State {
    std::uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::uint8_t block[64];
    std::size_t used = 0;
    std::uint64_t total = 0;
    static std::uint32_t rotate(std::uint32_t v, int n) { return v >> n | v << (32 - n); }
    void compress(const std::uint8_t* p) {
        static const std::uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
            0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
            0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
            0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
            0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
            0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        std::uint32_t w[64], s[8];
        for (int i = 0; i < 16; ++i)
            w[i] = static_cast<std::uint32_t>(p[i * 4]) << 24 | static_cast<std::uint32_t>(p[i * 4 + 1]) << 16 | static_cast<std::uint32_t>(p[i * 4 + 2]) << 8 | p[i * 4 + 3];
        for (int i = 16; i < 64; ++i)
            w[i] = w[i - 16] + (rotate(w[i - 15], 7) ^ rotate(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] +
                   (rotate(w[i - 2], 17) ^ rotate(w[i - 2], 19) ^ w[i - 2] >> 10);
        std::memcpy(s, h, sizeof(s));
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t a = s[7] + (rotate(s[4], 6) ^ rotate(s[4], 11) ^ rotate(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + k[i] + w[i];
            const std::uint32_t b = (rotate(s[0], 2) ^ rotate(s[0], 13) ^ rotate(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            for (int j = 7; j > 0; --j) s[j] = s[j - 1];
            s[4] += a;
            s[0] = a + b;
        }
        for (int i = 0; i < 8; ++i) h[i] += s[i];
    }
    void update(const std::uint8_t* data, std::size_t size) {
        total += size;
        while (size) {
            const std::size_t part = size < 64 - used ? size : 64 - used;
            std::memcpy(block + used, data, part);
            used += part;
            data += part;
            size -= part;
            if (used == 64) { compress(block); used = 0; }
        }
    }
    Digest finish() {
        const std::uint64_t bits = total * 8;
        const std::uint8_t one = 0x80, zero = 0;
        update(&one, 1);
        while (used != 56) update(&zero, 1);
        std::uint8_t length[8];
        for (int i = 0; i < 8; ++i) length[i] = static_cast<std::uint8_t>(bits >> (56 - 8 * i));
        update(length, 8);
        Digest out;
        for (std::size_t i = 0; i < 32; ++i) out[i] = static_cast<std::uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
        return out;
    }
};
#endif

Sha256::Sha256() : state_(new State) {}
Sha256::~Sha256() = default;
void Sha256::update(const void* data, std::size_t size) { state_->update(static_cast<const std::uint8_t*>(data), size); }
std::string Sha256::hex() {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (const auto byte : state_->finish()) { out += digits[byte >> 4]; out += digits[byte & 15]; }
    return out;
}

}  // namespace surya
