#include "infra/local_secret_obfuscator.hpp"

#include <cstdint>
#include <vector>

namespace dailycard::infra {

namespace {

constexpr const char* kPrefix = "dc1:";
constexpr const char* kHexDigits = "0123456789abcdef";

std::uint64_t fnv1a64(std::string_view data, std::uint64_t seed = 14695981039346656037ULL) noexcept {
    std::uint64_t h = seed;
    for (unsigned char b : data) {
        h ^= static_cast<std::uint64_t>(b);
        h *= 1099511628211ULL;
    }
    return h;
}

std::uint64_t splitMix64(std::uint64_t& state) noexcept {
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
}

std::string bytesToHex(const std::vector<unsigned char>& bytes) {
    std::string out;
    out.reserve(bytes.size() * 2U);
    for (unsigned char b : bytes) {
        out.push_back(kHexDigits[(b >> 4U) & 0x0FU]);
        out.push_back(kHexDigits[b & 0x0FU]);
    }
    return out;
}

int hexVal(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool hexToBytes(std::string_view hex, std::vector<unsigned char>& out) {
    if ((hex.size() % 2U) != 0U) {
        return false;
    }
    out.clear();
    out.reserve(hex.size() / 2U);
    for (std::size_t i = 0; i < hex.size(); i += 2U) {
        const int hi = hexVal(hex[i]);
        const int lo = hexVal(hex[i + 1U]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out.push_back(static_cast<unsigned char>((hi << 4) | lo));
    }
    return true;
}

} // namespace

LocalSecretObfuscator::LocalSecretObfuscator(std::string machineSalt)
    : salt_(machineSalt.empty() ? "dailycard-local-obf-v1" : std::move(machineSalt)) {}

Result<std::string> LocalSecretObfuscator::protect(const std::string& plainText) const {
    if (plainText.empty()) {
        return std::string{};
    }

    std::uint64_t prngState = fnv1a64(salt_);
    std::vector<unsigned char> payload;
    payload.reserve(plainText.size() + 8U);

    for (std::size_t i = 0; i < plainText.size(); ++i) {
        const unsigned char mask = static_cast<unsigned char>(splitMix64(prngState) & 0xFFU);
        payload.push_back(static_cast<unsigned char>(plainText[i]) ^ mask);
    }

    // Append 8-byte keyed integrity tag so corrupted ciphertexts fail deterministically.
    const std::uint64_t tag = fnv1a64(plainText, fnv1a64(salt_, 0xA5A55A5AA5A55A5AULL));
    for (int k = 0; k < 8; ++k) {
        payload.push_back(static_cast<unsigned char>((tag >> (k * 8)) & 0xFFU));
    }

    return std::string(kPrefix) + bytesToHex(payload);
}

Result<std::string> LocalSecretObfuscator::unprotect(const std::string& cipherText) const {
    if (cipherText.empty()) {
        return std::string{};
    }

    constexpr std::size_t kPrefixLen = 4U; // "dc1:"
    if (cipherText.rfind(kPrefix, 0) != 0) {
        return fail(ErrorCode::StorageIoError,
                    "LocalSecretObfuscator",
                    "Unrecognized secret envelope prefix");
    }

    std::vector<unsigned char> payload;
    if (!hexToBytes(std::string_view(cipherText).substr(kPrefixLen), payload) ||
        payload.size() < 8U) {
        return fail(ErrorCode::StorageIoError,
                    "LocalSecretObfuscator",
                    "Malformed hex secret payload");
    }

    const std::size_t dataLen = payload.size() - 8U;
    std::uint64_t prngState = fnv1a64(salt_);
    std::string plain(dataLen, '\0');
    for (std::size_t i = 0; i < dataLen; ++i) {
        const unsigned char mask = static_cast<unsigned char>(splitMix64(prngState) & 0xFFU);
        plain[i] = static_cast<char>(payload[i] ^ mask);
    }

    std::uint64_t storedTag = 0;
    for (int k = 0; k < 8; ++k) {
        storedTag |= (static_cast<std::uint64_t>(payload[dataLen + static_cast<std::size_t>(k)])
                      << (k * 8));
    }
    const std::uint64_t expectedTag = fnv1a64(plain, fnv1a64(salt_, 0xA5A55A5AA5A55A5AULL));
    if (storedTag != expectedTag) {
        return fail(ErrorCode::StorageIoError,
                    "LocalSecretObfuscator",
                    "Secret integrity check failed");
    }
    return plain;
}

} // namespace dailycard::infra
