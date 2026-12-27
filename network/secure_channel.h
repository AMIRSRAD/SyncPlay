#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Encrypts one connection between two 2.x peers (docs/v2/SESSION-CORE.md, "Secure channel").
// Pure state machine: no sockets, no threads, so it can be tested byte by byte.
// The guest speaks first. Both prove they know the room code before any session message moves.
//
//   guest: hello  ->  host: hello  ->  guest: confirm  ->  host: confirm (Ready)  ->  guest Ready
//
// Host: one onHandshake() that ends in Failed is one wrong guess at the code; count it for that
// address, and close the socket after sending the returned text. seal() and open() may run on
// two different threads; calls of the same one must not overlap, and sealed frames must be sent
// in the order they were sealed.
class SecureChannel {
public:
    enum class Role { Guest, Host };
    enum class State { Handshake, Ready, Failed };

    // The code or password must already be in the one form both sides use (trimmed, upper case
    // for codes): a different spelling is a different code. An empty code still encrypts, but
    // proves nothing about who is there; a host may offer it for knocks.
    SecureChannel(Role role, std::string roomCode);
    // Host whose room opens with any of up to 4 secrets (code, password, "" for knocks).
    SecureChannel(Role role, std::vector<std::string> roomCodes);
    ~SecureChannel();

    std::optional<std::string> firstMessage();       // guest's hello; nothing for the host
    // Feeds a handshake text message; returns the text to send back, if any.
    std::optional<std::string> onHandshake(std::string_view json);
    static bool looksLikeHello(std::string_view json);
    State state() const;
    // Host, once Ready: which of its codes the guest used. -1 before that.
    int codeIndex() const;
    // Once Failed: "wrong_code", "newer_version", "bad_message" or "tampered".
    std::string failure() const;

    // After Ready. kind: 0 text (JSON), 1 binary. Fails (nullopt) on tampering, replay or reorder.
    // Sealing adds kOverhead bytes. After one failed open() the channel is Failed for good:
    // the transport delivers in order, so a bad frame means somebody is interfering.
    static constexpr size_t kOverhead = 17;
    std::vector<std::byte> seal(uint8_t kind, const uint8_t* data, size_t size);
    std::optional<std::vector<uint8_t>> open(const std::byte* data, size_t size, uint8_t& kind);

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
