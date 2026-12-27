// Why a password-authenticated key exchange (CPace) and not "X25519, then mix the code into HKDF":
// in the simple design whoever answers one handshake knows the X25519 secret and receives a MAC
// that depends only on the code. They can then try all 2^40 codes offline in minutes. Here the
// code picks the curve point the exchange starts from, so a recorded or intercepted handshake
// fits every code equally well. One handshake is worth one guess, made live and noticed.
//
// Covered: listeners; someone in the middle; old recordings after the code leaks (fresh keys each
// time); 6-character codes and weak passwords against offline guessing.
// Not covered:
//  - Live guessing. The caller has to limit wrong codes per address (the relay server does).
//    A fake host gets one guess per code slot (at most 4) each time a guest connects to it.
//  - Anyone who has the code is inside: other guests can impersonate the host to each other if
//    they can also redirect traffic.
//  - Removing `hello` so that a peer believes it talks to 1.x. Only `v=2` in the link prevents it.
//  - Sizes and timing of frames, and denial of service.
// The guest confirms first, so a host that never sees a good confirm has given nothing away.
#include "secure_channel.h"

#include <atomic>

#include <nlohmann/json.hpp>

#include "../core/base64.h"
#include "cpace.h"

using nlohmann::json;

namespace {
constexpr int kVersion = 2;
constexpr size_t kMaxCodes = 4;
constexpr size_t kMaxHandshakeText = 2048;
constexpr std::string_view kChannel = "SyncPlay 2 secure channel";
constexpr std::string_view kGuestData = "guest v2";

std::string Encode(const Key32& key) {
    return Base64Encode({key.begin(), key.end()});
}

template <size_t N>
bool Decode(const json& value, std::array<uint8_t, N>& out) {
    if (!value.is_string() || value.get_ref<const std::string&>().size() > N * 2)
        return false;
    const Bytes raw = Base64Decode(value.get_ref<const std::string&>());
    if (raw.size() != N)
        return false;
    std::copy(raw.begin(), raw.end(), out.begin());
    return true;
}

std::string_view View(const Bytes& data) {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

template <size_t N>
std::string_view View(const std::array<uint8_t, N>& data) {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

json ParseHandshake(std::string_view text) {
    if (text.empty() || text.size() > kMaxHandshakeText)
        return {};
    json parsed = json::parse(text, nullptr, false);
    return parsed.is_object() ? parsed : json();
}

std::string Type(const json& message) {
    const auto it = message.find("type");
    return it != message.end() && it->is_string() ? it->get<std::string>() : std::string();
}

// What the host's hello said, bound to every slot, so no slot can be swapped or dropped.
std::string HostData(const std::vector<Key32>& pubs, size_t index) {
    std::string out = "host v2 ";
    out.push_back(static_cast<char>(pubs.size()));
    out.push_back(static_cast<char>(index));
    for (const Key32& pub : pubs)
        out.append(View(pub));
    return out;
}

// All keys of one session (HKDF-SHA256, one block each).
struct Keys {
    Key32 guestConfirm{}, hostConfirm{}, guestKey{}, hostKey{}, guestIv{}, hostIv{};

    Keys() = default;
    explicit Keys(const Bytes& secret) {
        constexpr std::string_view salt = "SyncPlay 2 keys";
        Key32 prk = HmacSha256(salt.data(), salt.size(), View(secret));
        const auto expand = [&](std::string_view label) {
            return HmacSha256(prk.data(), prk.size(), std::string(label) + '\x01');
        };
        guestConfirm = expand("confirm guest");
        hostConfirm = expand("confirm host");
        guestKey = expand("key guest to host");
        hostKey = expand("key host to guest");
        guestIv = expand("iv guest to host");
        hostIv = expand("iv host to guest");
        WipeMemory(prk.data(), prk.size());
    }
    Keys(const Keys&) = default;
    Keys& operator=(const Keys&) = default;
    ~Keys() { WipeMemory(this, sizeof(*this)); }
};

Key32 ConfirmTag(const Key32& key, std::string_view role) {
    return HmacSha256(key.data(), key.size(), role);
}

// One direction of the finished channel: its key and how many frames have gone by.
struct Direction {
    std::unique_ptr<AesGcm> cipher;
    Key32 iv{};
    uint64_t counter = 0;

    AesGcm::Iv next() {
        AesGcm::Iv out{};
        std::copy_n(iv.begin(), out.size(), out.begin());
        for (int i = 0; i < 8; ++i)
            out[11 - i] ^= static_cast<uint8_t>(counter >> (8 * i));
        ++counter;
        return out;
    }
};
} // namespace

struct SecureChannel::Impl {
    Role role;
    std::vector<std::string> codes;
    std::atomic<State> state{State::Handshake};
    std::atomic<const char*> failure{""}; // literals only
    int codeIndex = -1;

    Bytes sid;
    Key32 scalar{};          // guest
    Key32 pub{};             // guest
    std::vector<Keys> slots; // one per code of the host
    std::vector<Key32> expected; // guest: the host's proof for each slot
    bool sentHello = false;
    bool gotHello = false;

    Direction out, in;

    ~Impl() {
        WipeMemory(scalar.data(), scalar.size());
        for (std::string& code : codes)
            WipeMemory(code.data(), code.size());
    }

    void fail(const char* reason) {
        if (state.load() == State::Failed)
            return;
        failure.store(reason);
        state.store(State::Failed);
        slots.clear();
    }

    void ready(size_t index) {
        const Keys& keys = slots[index];
        const bool guest = role == Role::Guest;
        out.cipher = std::make_unique<AesGcm>(guest ? keys.guestKey : keys.hostKey, true);
        in.cipher = std::make_unique<AesGcm>(guest ? keys.hostKey : keys.guestKey, false);
        out.iv = guest ? keys.guestIv : keys.hostIv;
        in.iv = guest ? keys.hostIv : keys.guestIv;
        codeIndex = static_cast<int>(index);
        slots.clear();
        WipeMemory(scalar.data(), scalar.size());
        state.store(State::Ready);
    }

    std::string hello() {
        sentHello = true;
        sid = RandomBytes(16);
        scalar = cpace::RandomScalar();
        const auto point =
            cpace::Multiply(scalar, cpace::Generator(codes.front(), kChannel, View(sid)));
        if (!point)
            throw std::runtime_error("key exchange failed");
        pub = *point;
        return json{{"type", "hello"}, {"v", kVersion}, {"sid", Base64Encode(sid)}, {"pub", Encode(pub)}}
            .dump();
    }

    std::optional<std::string> hostHello(const json& message) {
        std::array<uint8_t, 16> guestSid{};
        Key32 guestPub{};
        if (!Decode(message.value("sid", json()), guestSid) ||
            !Decode(message.value("pub", json()), guestPub)) {
            fail("bad_message");
            return std::nullopt;
        }
        std::vector<Key32> pubs;
        std::vector<std::optional<Key32>> shared;
        for (const std::string& code : codes) {
            Key32 secret = cpace::RandomScalar();
            const auto mine =
                cpace::Multiply(secret, cpace::Generator(code, kChannel, View(guestSid)));
            shared.push_back(cpace::Multiply(secret, guestPub));
            WipeMemory(secret.data(), secret.size());
            if (!mine || !shared.back()) { // a point chosen to force a known key
                fail("bad_message");
                return std::nullopt;
            }
            pubs.push_back(*mine);
        }
        json list = json::array();
        for (size_t i = 0; i < pubs.size(); ++i) {
            slots.emplace_back(cpace::SessionKey(View(guestSid), *shared[i], guestPub, kGuestData,
                                                 pubs[i], HostData(pubs, i)));
            list.push_back(Encode(pubs[i]));
        }
        return json{{"type", "hello"}, {"v", kVersion}, {"pub", list}}.dump();
    }

    std::optional<std::string> guestHello(const json& message) {
        const json list = message.value("pub", json());
        if (!list.is_array() || list.empty() || list.size() > kMaxCodes) {
            fail("bad_message");
            return std::nullopt;
        }
        std::vector<Key32> pubs(list.size());
        for (size_t i = 0; i < list.size(); ++i) {
            if (!Decode(list[i], pubs[i])) {
                fail("bad_message");
                return std::nullopt;
            }
        }
        json macs = json::array();
        for (size_t i = 0; i < pubs.size(); ++i) {
            const auto shared = cpace::Multiply(scalar, pubs[i]);
            if (!shared) {
                fail("bad_message");
                return std::nullopt;
            }
            slots.emplace_back(cpace::SessionKey(View(sid), *shared, pub, kGuestData, pubs[i],
                                                 HostData(pubs, i)));
            macs.push_back(Encode(ConfirmTag(slots.back().guestConfirm, "guest")));
        }
        return json{{"type", "confirm"}, {"mac", macs}}.dump();
    }

    std::optional<std::string> hostConfirm(const json& message) {
        const json macs = message.value("mac", json());
        int match = -1;
        if (macs.is_array() && macs.size() == slots.size()) {
            for (size_t i = 0; i < slots.size(); ++i) {
                Key32 mac{};
                const Key32 want = ConfirmTag(slots[i].guestConfirm, "guest");
                if (Decode(macs[i], mac) && SameBytes(mac.data(), want.data(), mac.size()))
                    match = static_cast<int>(i);
            }
        }
        if (match < 0) {
            fail("wrong_code");
            return json{{"type", "confirm"}, {"error", "wrong_code"}}.dump();
        }
        const Key32 proof = ConfirmTag(slots[match].hostConfirm, "host");
        ready(static_cast<size_t>(match));
        return json{{"type", "confirm"}, {"mac", Encode(proof)}}.dump();
    }

    void guestConfirm(const json& message) {
        Key32 mac{};
        if (Decode(message.value("mac", json()), mac)) {
            int match = -1;
            for (size_t i = 0; i < slots.size(); ++i) {
                const Key32 want = ConfirmTag(slots[i].hostConfirm, "host");
                if (SameBytes(mac.data(), want.data(), mac.size()))
                    match = static_cast<int>(i);
            }
            if (match >= 0)
                return ready(static_cast<size_t>(match));
        }
        // Either the host says so, or it could not prove the code itself.
        fail("wrong_code");
    }

    std::optional<std::string> handle(const json& message) {
        const std::string type = Type(message);
        const bool wantHello = role == Role::Host ? !gotHello : sentHello && !gotHello;
        if (type == "hello" && wantHello) {
            gotHello = true;
            const json version = message.value("v", json());
            if (!version.is_number_integer() || version.get<int64_t>() < kVersion) {
                fail("bad_message");
                return std::nullopt;
            }
            // A newer peer starts with what this version understands, or cannot talk to us.
            if (role == Role::Guest && version.get<int64_t>() != kVersion) {
                fail("newer_version");
                return std::nullopt;
            }
            return role == Role::Host ? hostHello(message) : guestHello(message);
        }
        if (type == "confirm" && gotHello) {
            if (role == Role::Host)
                return hostConfirm(message);
            guestConfirm(message);
            return std::nullopt;
        }
        fail("bad_message");
        return std::nullopt;
    }
};

SecureChannel::SecureChannel(Role role, std::string roomCode)
        : SecureChannel(role, std::vector<std::string>{std::move(roomCode)}) {}

SecureChannel::SecureChannel(Role role, std::vector<std::string> roomCodes)
        : m(std::make_unique<Impl>()) {
    m->role = role;
    m->codes = std::move(roomCodes);
    if (m->codes.empty() || m->codes.size() > kMaxCodes ||
        (role == Role::Guest && m->codes.size() != 1))
        m->fail("bad_message");
}

SecureChannel::~SecureChannel() = default;

std::optional<std::string> SecureChannel::firstMessage() {
    if (m->role != Role::Guest || m->sentHello || m->state.load() != State::Handshake)
        return std::nullopt;
    try {
        return m->hello();
    } catch (const std::exception&) {
        m->fail("bad_message");
        return std::nullopt;
    }
}

std::optional<std::string> SecureChannel::onHandshake(std::string_view text) {
    if (m->state.load() != State::Handshake)
        return std::nullopt;
    try {
        return m->handle(ParseHandshake(text));
    } catch (const std::exception&) {
        m->fail("bad_message");
        return std::nullopt;
    }
}

bool SecureChannel::looksLikeHello(std::string_view text) {
    return Type(ParseHandshake(text)) == "hello";
}

SecureChannel::State SecureChannel::state() const {
    return m->state.load();
}

int SecureChannel::codeIndex() const {
    return m->state.load() == State::Ready && m->role == Role::Host ? m->codeIndex : -1;
}

std::string SecureChannel::failure() const {
    return m->state.load() == State::Failed ? m->failure.load() : "";
}

std::vector<std::byte> SecureChannel::seal(uint8_t kind, const uint8_t* data, size_t size) {
    if (m->state.load() != State::Ready)
        return {};
    std::vector<std::byte> out(size + kOverhead);
    if (!m->out.cipher->seal(m->out.next(), {}, data, size, &kind, 1,
                             reinterpret_cast<uint8_t*>(out.data())))
        return {};
    return out;
}

std::optional<std::vector<uint8_t>> SecureChannel::open(const std::byte* data, size_t size,
                                                        uint8_t& kind) {
    if (m->state.load() != State::Ready)
        return std::nullopt;
    if (size >= kOverhead) {
        std::vector<uint8_t> plain(size - AesGcm::kTagSize);
        if (m->in.cipher->open(m->in.next(), {}, reinterpret_cast<const uint8_t*>(data), size,
                               plain.data()) &&
            plain.back() <= 1) {
            kind = plain.back();
            plain.pop_back();
            return plain;
        }
    }
    m->fail("tampered");
    return std::nullopt;
}
