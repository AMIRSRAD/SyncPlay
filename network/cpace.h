#pragma once

#include <optional>
#include <string_view>

#include "crypto_box.h"

// CPace over X25519 with SHA-512 (draft-irtf-cfrg-cpace, suite CPACE-X25519-SHA512): a key
// exchange from a short shared secret that gives nobody anything to test guesses against
// offline. Checked against the draft's own test vector in links_tests.
namespace cpace {

// The curve point both sides start from; only someone who knows the code can work it out.
Key32 Generator(std::string_view code, std::string_view channel, std::string_view sid);
Key32 RandomScalar();
// scalar * point. Nothing when the point was chosen to give a known result.
std::optional<Key32> Multiply(const Key32& scalar, const Key32& point);
// Both ends get the same 64 bytes from the same exchange, and unrelated ones otherwise.
Bytes SessionKey(std::string_view sid, const Key32& shared, const Key32& guestPub,
                 std::string_view guestData, const Key32& hostPub, std::string_view hostData);

} // namespace cpace
