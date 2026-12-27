#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "../core/sha1.h"

// Letters that cannot be mistaken for one another, as in 1.x.
inline bool IsCodeLetter(char c) {
    return std::string_view("ABCDEFGHJKLMNPQRSTUVWXYZ23456789").find(c) != std::string_view::npos;
}

// The one spelling both sides use for a code or password: no spaces or dashes, capitals.
// Other alphabets are left as typed.
inline std::string NormalizeRoomCode(const std::string& typed) {
    std::string out;
    for (const char c : typed) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc <= ' ' || c == '-')
            continue;
        out.push_back(c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c);
    }
    return out;
}

// 8 characters in 2.x, 6 in 1.x. (A password can look the same.)
inline bool LooksLikeRoomCode(const std::string& normalized) {
    if (normalized.size() != 8 && normalized.size() != 6)
        return false;
    for (const char c : normalized)
        if (!IsCodeLetter(c))
            return false;
    return true;
}

// "K7M2QX4P" -> "K7M2-QX4P"
inline std::string DisplayRoomCode(const std::string& code) {
    return code.size() == 8 ? code.substr(0, 4) + "-" + code.substr(4) : code;
}

// An address on this PC or in a private network: reached directly, never through a proxy.
inline bool IsLocalUrl(const std::string& url) {
    const size_t start = url.find("://");
    std::string host = start == std::string::npos ? url : url.substr(start + 3);
    host = host.substr(0, host.find_first_of(":/"));
    if (host == "localhost" || host.rfind("127.", 0) == 0 || host.rfind("10.", 0) == 0 ||
        host.rfind("192.168.", 0) == 0 || host.rfind("169.254.", 0) == 0)
        return true;
    if (host.rfind("172.", 0) != 0)
        return false;
    const int second = std::atoi(host.c_str() + 4);
    return second >= 16 && second <= 31;
}

// The name of the road an address belongs to.
inline std::string RoadKindOf(const std::string& url) {
    return IsLocalUrl(url) ? "lan" : "direct";
}

// A person's public id, made from a secret only their app knows.
inline std::string PidFromKey(const std::string& key) {
    return Sha1Hex(std::vector<uint8_t>(key.begin(), key.end())).substr(0, 16);
}
