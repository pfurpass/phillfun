#include "crypto.hpp"

#include <openssl/evp.h>

#include <memory>
#include <stdexcept>

namespace aether::crypto {

namespace {

template <size_t N>
std::array<uint8_t, N> digest(const EVP_MD* md, const void* data, size_t len) {
    std::array<uint8_t, N> out{};
    unsigned int out_len = 0;
    if (EVP_Digest(data, len, out.data(), &out_len, md, nullptr) != 1 || out_len != N) {
        throw std::runtime_error("EVP_Digest fehlgeschlagen");
    }
    return out;
}

struct CtxDeleter {
    void operator()(EVP_CIPHER_CTX* c) const { EVP_CIPHER_CTX_free(c); }
};
using CtxPtr = std::unique_ptr<EVP_CIPHER_CTX, CtxDeleter>;

}  // namespace

std::array<uint8_t, 64> sha3_512(const void* d, size_t n) { return digest<64>(EVP_sha3_512(), d, n); }
std::array<uint8_t, 32> sha3_256(const void* d, size_t n) { return digest<32>(EVP_sha3_256(), d, n); }
std::array<uint8_t, 32> sha256(const void* d, size_t n) { return digest<32>(EVP_sha256(), d, n); }
std::array<uint8_t, 20> sha1(const void* d, size_t n) { return digest<20>(EVP_sha1(), d, n); }

std::string hex(const uint8_t* data, size_t len) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string s;
    s.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        s.push_back(digits[data[i] >> 4]);
        s.push_back(digits[data[i] & 15]);
    }
    return s;
}

std::string base64_encode(const uint8_t* data, size_t len) {
    std::string out(4 * ((len + 2) / 3), '\0');
    if (len == 0) return {};
    const int n = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()), data, static_cast<int>(len));
    out.resize(static_cast<size_t>(n));
    return out;
}

std::optional<Bytes> base64_decode(std::string_view in) {
    std::string clean;
    clean.reserve(in.size());
    for (char c : in) {
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        const bool valid = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' ||
                           c == '/' || c == '=';
        if (!valid) return std::nullopt;
        clean.push_back(c);
    }
    if (clean.empty() || clean.size() % 4 != 0) return std::nullopt;
    size_t pad = 0;
    if (clean.back() == '=') ++pad;
    if (clean.size() >= 2 && clean[clean.size() - 2] == '=') ++pad;
    Bytes out(clean.size() / 4 * 3);
    const int n = EVP_DecodeBlock(out.data(), reinterpret_cast<const unsigned char*>(clean.data()),
                                  static_cast<int>(clean.size()));
    if (n < 0 || static_cast<size_t>(n) < pad) return std::nullopt;
    out.resize(static_cast<size_t>(n) - pad);
    return out;
}

GcmResult aes256gcm_encrypt(const std::array<uint8_t, 32>& key, const std::array<uint8_t, 12>& iv,
                            const Bytes& plaintext, std::string_view aad, std::array<uint8_t, 16>& tag) {
    GcmResult r;
    CtxPtr ctx(EVP_CIPHER_CTX_new());
    if (!ctx) return r;
    int len = 0;
    if (EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1) return r;
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) != 1) return r;
    if (EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), iv.data()) != 1) return r;
    if (!aad.empty() &&
        EVP_EncryptUpdate(ctx.get(), nullptr, &len, reinterpret_cast<const unsigned char*>(aad.data()),
                          static_cast<int>(aad.size())) != 1)
        return r;
    r.data.resize(plaintext.size() + 16);
    if (EVP_EncryptUpdate(ctx.get(), r.data.data(), &len, plaintext.data(), static_cast<int>(plaintext.size())) != 1)
        return r;
    int total = len;
    if (EVP_EncryptFinal_ex(ctx.get(), r.data.data() + total, &len) != 1) return r;
    total += len;
    r.data.resize(static_cast<size_t>(total));
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, 16, tag.data()) != 1) return r;
    r.ok = true;
    return r;
}

GcmResult aes256gcm_decrypt(const std::array<uint8_t, 32>& key, const std::array<uint8_t, 12>& iv,
                            const uint8_t* ciphertext, size_t clen, std::string_view aad,
                            const std::array<uint8_t, 16>& tag) {
    GcmResult r;
    CtxPtr ctx(EVP_CIPHER_CTX_new());
    if (!ctx) return r;
    int len = 0;
    if (EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1) return r;
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) != 1) return r;
    if (EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr, key.data(), iv.data()) != 1) return r;
    if (!aad.empty() &&
        EVP_DecryptUpdate(ctx.get(), nullptr, &len, reinterpret_cast<const unsigned char*>(aad.data()),
                          static_cast<int>(aad.size())) != 1)
        return r;
    r.data.resize(clen + 16);
    if (EVP_DecryptUpdate(ctx.get(), r.data.data(), &len, ciphertext, static_cast<int>(clen)) != 1) return r;
    int total = len;
    std::array<uint8_t, 16> t = tag;
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, 16, t.data()) != 1) return r;
    if (EVP_DecryptFinal_ex(ctx.get(), r.data.data() + total, &len) != 1) {
        r.data.clear();
        return r;  // Tag ungültig
    }
    total += len;
    r.data.resize(static_cast<size_t>(total));
    r.ok = true;
    return r;
}

}  // namespace aether::crypto
