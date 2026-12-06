// AETHER-CORE – dünne, typsichere Hülle um OpenSSL (Hashes, Base64, AES-256-GCM)
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aether::crypto {

using Bytes = std::vector<uint8_t>;

std::array<uint8_t, 64> sha3_512(const void* data, size_t len);
std::array<uint8_t, 32> sha3_256(const void* data, size_t len);
std::array<uint8_t, 32> sha256(const void* data, size_t len);
std::array<uint8_t, 20> sha1(const void* data, size_t len);

std::string hex(const uint8_t* data, size_t len);
std::string base64_encode(const uint8_t* data, size_t len);
std::optional<Bytes> base64_decode(std::string_view in);

struct GcmResult {
    bool ok = false;
    Bytes data;
};

// AES-256-GCM. tag ist 16 Byte, iv 12 Byte.
GcmResult aes256gcm_encrypt(const std::array<uint8_t, 32>& key, const std::array<uint8_t, 12>& iv,
                            const Bytes& plaintext, std::string_view aad, std::array<uint8_t, 16>& tag);
GcmResult aes256gcm_decrypt(const std::array<uint8_t, 32>& key, const std::array<uint8_t, 12>& iv,
                            const uint8_t* ciphertext, size_t len, std::string_view aad,
                            const std::array<uint8_t, 16>& tag);

}  // namespace aether::crypto
