#include "cpace.h"

#include <algorithm>
#include <stdexcept>

#include <openssl/bn.h>
#include <openssl/evp.h>

namespace cpace {
namespace {

constexpr std::string_view kDsi = "CPace255";

std::string_view View(const Key32& key) {
    return {reinterpret_cast<const char*>(key.data()), key.size()};
}

// Length as LEB128, then the bytes: two different inputs never look the same when joined.
void Append(Bytes& out, std::string_view part) {
    size_t n = part.size();
    do {
        out.push_back(static_cast<uint8_t>((n & 0x7F) | (n > 0x7F ? 0x80 : 0)));
        n >>= 7;
    } while (n);
    out.insert(out.end(), part.begin(), part.end());
}

size_t LengthWithPrefix(size_t n) {
    size_t prefix = 1;
    for (size_t rest = n >> 7; rest; rest >>= 7)
        ++prefix;
    return n + prefix;
}

struct Bn {
    BIGNUM* v = BN_new();
    Bn() {
        if (!v)
            throw std::bad_alloc();
    }
    ~Bn() { BN_clear_free(v); }
    Bn(const Bn&) = delete;
    Bn& operator=(const Bn&) = delete;
    operator BIGNUM*() const { return v; }
};

// Elligator 2 for Curve25519: turns 255 random bits into a curve point without revealing them.
Key32 MapToCurve(Key32 r255) {
    struct Ctx {
        BN_CTX* c = BN_CTX_new();
        ~Ctx() { BN_CTX_free(c); }
    } ctx;
    Bn p, a, r, v, t, w, e, one;
    r255[31] &= 0x7F;
    bool ok = ctx.c && BN_one(one) && BN_lshift(p, one, 255) && BN_sub_word(p, 19) &&
              BN_set_word(a, 486662) && BN_lebin2bn(r255.data(), 32, r);
    BN_set_flags(r, BN_FLG_CONSTTIME);
    // v = -A / (1 + 2 r^2), the inverse taken as a power so that its time tells nothing
    ok = ok && BN_mod_sqr(t, r, p, ctx.c) && BN_mod_lshift1(t, t, p, ctx.c) &&
         BN_mod_add(t, t, one, p, ctx.c) && BN_copy(e, p) && BN_sub_word(e, 2) &&
         BN_mod_exp_mont_consttime(t, t, e, p, ctx.c, nullptr) && BN_mod_mul(v, a, t, p, ctx.c) &&
         BN_mod_sub(v, p, v, p, ctx.c);
    // w = v^3 + A v^2 + v; is it a square?
    ok = ok && BN_mod_add(w, v, a, p, ctx.c) && BN_mod_mul(w, w, v, p, ctx.c) &&
         BN_mod_add(w, w, one, p, ctx.c) && BN_mod_mul(w, w, v, p, ctx.c) && BN_copy(e, p) &&
         BN_sub_word(e, 1) && BN_rshift1(e, e) &&
         BN_mod_exp_mont_consttime(w, w, e, p, ctx.c, nullptr);
    // x = v if it is, else -v - A. Both are computed either way.
    ok = ok && BN_mod_add(t, v, a, p, ctx.c) && BN_mod_sub(t, p, t, p, ctx.c);
    Key32 square{}, other{}, out{};
    ok = ok && BN_bn2lebinpad(v, square.data(), 32) == 32 && BN_bn2lebinpad(t, other.data(), 32) == 32;
    if (!ok)
        throw std::runtime_error("key exchange arithmetic failed");
    const uint8_t mask = BN_is_one(w) ? 0xFF : 0x00;
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = static_cast<uint8_t>((square[i] & mask) | (other[i] & ~mask));
    return out;
}

} // namespace

Key32 Generator(std::string_view code, std::string_view channel, std::string_view sid) {
    // Zeros fill the first hash block, so hashing takes the same time for any short code.
    const size_t used = LengthWithPrefix(code.size()) + LengthWithPrefix(kDsi.size()) + 1;
    const std::string zeros(used < 128 ? 128 - used : 0, '\0');
    Bytes text;
    for (std::string_view part : {kDsi, code, std::string_view(zeros), channel, sid})
        Append(text, part);
    Bytes hash = Sha512(text);
    Key32 field{};
    std::copy_n(hash.begin(), field.size(), field.begin());
    WipeMemory(text.data(), text.size());
    WipeMemory(hash.data(), hash.size());
    return MapToCurve(field);
}

Key32 RandomScalar() {
    Bytes random = RandomBytes(32);
    Key32 out{};
    std::copy(random.begin(), random.end(), out.begin());
    WipeMemory(random.data(), random.size());
    return out;
}

std::optional<Key32> Multiply(const Key32& scalar, const Key32& point) {
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> priv(
        EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, nullptr, scalar.data(), scalar.size()),
        EVP_PKEY_free);
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> peer(
        EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, point.data(), point.size()),
        EVP_PKEY_free);
    if (!priv || !peer)
        return std::nullopt;
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> ctx(
        EVP_PKEY_CTX_new(priv.get(), nullptr), EVP_PKEY_CTX_free);
    Key32 out{};
    size_t size = out.size();
    if (!ctx || EVP_PKEY_derive_init(ctx.get()) != 1 ||
        EVP_PKEY_derive_set_peer(ctx.get(), peer.get()) != 1 ||
        EVP_PKEY_derive(ctx.get(), out.data(), &size) != 1 || size != out.size())
        return std::nullopt;
    if (out == Key32{})
        return std::nullopt;
    return out;
}

Bytes SessionKey(std::string_view sid, const Key32& shared, const Key32& guestPub,
                 std::string_view guestData, const Key32& hostPub, std::string_view hostData) {
    Bytes text;
    for (std::string_view part :
         {std::string_view("CPace255_ISK"), sid, View(shared), View(guestPub), guestData, View(hostPub), hostData})
        Append(text, part);
    Bytes out = Sha512(text);
    WipeMemory(text.data(), text.size());
    return out;
}

} // namespace cpace
