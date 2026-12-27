#include "crypto_box.h"

#include <climits>
#include <stdexcept>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

Bytes RandomBytes(size_t count) {
    Bytes out(count);
    if (count && RAND_bytes(out.data(), static_cast<int>(count)) != 1)
        throw std::runtime_error("no secure random numbers available");
    return out;
}

void WipeMemory(void* data, size_t size) {
    if (data && size)
        OPENSSL_cleanse(data, size);
}

bool SameBytes(const void* a, const void* b, size_t size) {
    return CRYPTO_memcmp(a, b, size) == 0;
}

Key32 HmacSha256(const void* key, size_t keySize, std::string_view data) {
    Key32 out{};
    unsigned int len = 0;
    if (!HMAC(EVP_sha256(), key, static_cast<int>(keySize),
              reinterpret_cast<const unsigned char*>(data.data()), data.size(), out.data(), &len))
        throw std::runtime_error("HMAC failed");
    return out;
}

Bytes Sha512(const Bytes& data) {
    Bytes out(64);
    unsigned int len = 0;
    if (EVP_Digest(data.data(), data.size(), out.data(), &len, EVP_sha512(), nullptr) != 1)
        throw std::runtime_error("SHA-512 failed");
    return out;
}

Bytes StretchCode(std::string_view code, std::string_view salt, size_t outSize) {
    Bytes out(outSize);
    if (EVP_PBE_scrypt(code.data(), code.size(),
                       reinterpret_cast<const unsigned char*>(salt.data()), salt.size(), 1u << 15,
                       8, 1, 64u * 1024 * 1024, out.data(), out.size()) != 1)
        throw std::runtime_error("scrypt failed");
    return out;
}

#define CTX static_cast<EVP_CIPHER_CTX*>(m_ctx)

AesGcm::AesGcm(const Key32& key, bool encrypt) : m_ctx(EVP_CIPHER_CTX_new()) {
    if (!m_ctx || EVP_CipherInit_ex(CTX, EVP_aes_256_gcm(), nullptr, key.data(), nullptr,
                                    encrypt ? 1 : 0) != 1) {
        EVP_CIPHER_CTX_free(CTX);
        throw std::runtime_error("AES-GCM is not available");
    }
}

AesGcm::~AesGcm() {
    EVP_CIPHER_CTX_free(CTX); // also wipes the key
}

bool AesGcm::seal(const Iv& iv, std::string_view aad, const uint8_t* data, size_t size,
                  const uint8_t* tail, size_t tailSize, uint8_t* out) {
    if (size > INT_MAX || tailSize > INT_MAX)
        return false;
    int len = 0;
    if (EVP_EncryptInit_ex(CTX, nullptr, nullptr, nullptr, iv.data()) != 1)
        return false;
    if (!aad.empty() &&
        EVP_EncryptUpdate(CTX, nullptr, &len, reinterpret_cast<const unsigned char*>(aad.data()),
                          static_cast<int>(aad.size())) != 1)
        return false;
    if (size && EVP_EncryptUpdate(CTX, out, &len, data, static_cast<int>(size)) != 1)
        return false;
    out += size;
    if (tailSize && EVP_EncryptUpdate(CTX, out, &len, tail, static_cast<int>(tailSize)) != 1)
        return false;
    out += tailSize;
    return EVP_EncryptFinal_ex(CTX, out, &len) == 1 &&
           EVP_CIPHER_CTX_ctrl(CTX, EVP_CTRL_GCM_GET_TAG, kTagSize, out) == 1;
}

bool AesGcm::open(const Iv& iv, std::string_view aad, const uint8_t* data, size_t size,
                  uint8_t* out) {
    if (size < kTagSize || size > INT_MAX)
        return false;
    const size_t body = size - kTagSize;
    int len = 0;
    if (EVP_DecryptInit_ex(CTX, nullptr, nullptr, nullptr, iv.data()) != 1)
        return false;
    if (!aad.empty() &&
        EVP_DecryptUpdate(CTX, nullptr, &len, reinterpret_cast<const unsigned char*>(aad.data()),
                          static_cast<int>(aad.size())) != 1)
        return false;
    if (body && EVP_DecryptUpdate(CTX, out, &len, data, static_cast<int>(body)) != 1)
        return false;
    uint8_t tag[kTagSize];
    std::copy(data + body, data + size, tag);
    uint8_t rest[16];
    return EVP_CIPHER_CTX_ctrl(CTX, EVP_CTRL_GCM_SET_TAG, kTagSize, tag) == 1 &&
           EVP_DecryptFinal_ex(CTX, rest, &len) == 1;
}

#undef CTX
