#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The few cryptographic pieces the connection code needs, all from OpenSSL.
using Bytes = std::vector<uint8_t>;
using Key32 = std::array<uint8_t, 32>;

Bytes RandomBytes(size_t count); // throws if the system has no randomness to give
void WipeMemory(void* data, size_t size);
bool SameBytes(const void* a, const void* b, size_t size); // constant time
Key32 HmacSha256(const void* key, size_t keySize, std::string_view data);
Bytes Sha512(const Bytes& data);
// Slow on purpose: about 32 MB and 0.1 s for one try at a code (N=2^15, r=8, p=1).
Bytes StretchCode(std::string_view code, std::string_view salt, size_t outSize);

// AES-256-GCM under one key. One object per direction and thread.
class AesGcm {
public:
    using Iv = std::array<uint8_t, 12>;
    AesGcm(const Key32& key, bool encrypt);
    ~AesGcm();
    AesGcm(const AesGcm&) = delete;
    AesGcm& operator=(const AesGcm&) = delete;

    static constexpr size_t kTagSize = 16;
    // Output: ciphertext of data + tail, then the tag. Never use one IV twice.
    bool seal(const Iv& iv, std::string_view aad, const uint8_t* data, size_t size,
              const uint8_t* tail, size_t tailSize, uint8_t* out);
    // out needs size - kTagSize bytes and holds nothing useful when this returns false.
    bool open(const Iv& iv, std::string_view aad, const uint8_t* data, size_t size, uint8_t* out);

private:
    void* m_ctx;
};
