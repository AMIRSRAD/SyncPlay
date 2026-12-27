#pragma once

#include <map>
#include <optional>
#include <string>

#include "crypto_box.h"

// What the two ends of a direct connection write on the notice board: their WebRTC descriptions
// (addresses, one-time passwords, certificate fingerprint), sealed so that only somebody with
// the room code can read or make one.
//
// Everything comes from the code alone, because the code is all a guest has. Whoever watches a
// meeting server can therefore test guesses offline. scrypt makes one guess cost 32 MB and about
// 0.1 s: all 2^40 codes take thousands of processor years, and the codes of a room live for an
// evening. A weak password (rather than a generated code) does not have that margin. Reading an
// old box later reveals the addresses in it, not the session: that has its own DTLS keys.
struct P2pSecrets {
    std::string topic; // where the host listens; 20 letters and digits
    Key32 offerKey{};  // guest to host
    Key32 answerKey{}; // host to guest: an offer can never be passed off as an answer
    Key32 replyKey{};

    static P2pSecrets fromCode(const std::string& code); // slow, about 0.1 s
    // Where one guest listens for its answers.
    std::string replyTopic(const std::string& id) const;
    ~P2pSecrets();
};

struct P2pMessage {
    std::string id;    // one guest's attempt; its answers carry it back
    std::string sdp;
    int64_t time = 0;  // seconds since 1970, filled in by sealing
    std::string nonce; // differs for every box ever sealed
};

std::string SealP2pBox(const Key32& key, P2pMessage message);
std::optional<P2pMessage> OpenP2pBox(const Key32& key, const std::string& box);

// Refuses boxes seen before. Boxes older than kWindow are refused by their time, so only those
// younger need remembering. The window is wide because PC clocks are: a wrong time zone set by
// hand puts a clock hours off, and then nobody could join. Within it, a box recorded before the
// host was started can be played to it once; all that does is make the host try a dead guest.
class P2pReplayGuard {
public:
    static constexpr int64_t kWindow = 12 * 3600;
    bool fresh(const P2pMessage& message, int64_t now);

private:
    static constexpr size_t kMax = 20000;
    std::map<std::string, int64_t> m_seen; // nonce -> time in the box
};
