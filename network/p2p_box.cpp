#include "p2p_box.h"

#include <ctime>

#include <nlohmann/json.hpp>

#include "../core/base64.h"

using nlohmann::json;

namespace {
constexpr size_t kIvSize = 12;
constexpr size_t kPadTo = 1024; // box sizes say little about what is inside
constexpr size_t kMaxSdp = 8 * 1024;
constexpr size_t kMaxBoxText = 16 * 1024;

std::string TopicText(const uint8_t* bytes) {
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz234567";
    std::string out;
    for (int i = 0; i < 20; ++i)
        out += alphabet[bytes[i] & 31];
    return out;
}

bool IsHex(const std::string& text, size_t size) {
    return text.size() == size && text.find_first_not_of("0123456789abcdef") == std::string::npos;
}
} // namespace

P2pSecrets P2pSecrets::fromCode(const std::string& code) {
    Bytes raw = StretchCode(code, "SyncPlay 2 meeting place", 64);
    P2pSecrets out;
    out.topic = TopicText(raw.data());
    out.offerKey = HmacSha256(raw.data() + 32, 32, "offer");
    out.answerKey = HmacSha256(raw.data() + 32, 32, "answer");
    out.replyKey = HmacSha256(raw.data() + 32, 32, "reply topic");
    WipeMemory(raw.data(), raw.size());
    return out;
}

std::string P2pSecrets::replyTopic(const std::string& id) const {
    return TopicText(HmacSha256(replyKey.data(), replyKey.size(), id).data());
}

P2pSecrets::~P2pSecrets() {
    for (Key32* key : {&offerKey, &answerKey, &replyKey})
        WipeMemory(key->data(), key->size());
}

std::string SealP2pBox(const Key32& key, P2pMessage message) {
    if (!message.time)
        message.time = std::time(nullptr);
    std::string plain = json{{"v", 2}, {"t", message.time}, {"id", message.id}, {"sdp", message.sdp}}.dump();
    plain.resize((plain.size() + kPadTo - 1) / kPadTo * kPadTo, ' ');

    Bytes box = RandomBytes(kIvSize);
    AesGcm::Iv iv{};
    std::copy_n(box.begin(), kIvSize, iv.begin());
    box.resize(kIvSize + plain.size() + AesGcm::kTagSize);
    AesGcm cipher(key, true);
    if (!cipher.seal(iv, {}, reinterpret_cast<const uint8_t*>(plain.data()), plain.size(), nullptr,
                     0, box.data() + kIvSize))
        return {};
    return Base64Encode(box);
}

std::optional<P2pMessage> OpenP2pBox(const Key32& key, const std::string& text) {
    if (text.empty() || text.size() > kMaxBoxText)
        return std::nullopt;
    const Bytes box = Base64Decode(text);
    if (box.size() <= kIvSize + AesGcm::kTagSize)
        return std::nullopt;
    AesGcm::Iv iv{};
    std::copy_n(box.begin(), kIvSize, iv.begin());
    std::string plain(box.size() - kIvSize - AesGcm::kTagSize, '\0');
    AesGcm cipher(key, false);
    if (!cipher.open(iv, {}, box.data() + kIvSize, box.size() - kIvSize,
                     reinterpret_cast<uint8_t*>(plain.data())))
        return std::nullopt;
    const json parsed = json::parse(plain, nullptr, false);
    if (!parsed.is_object())
        return std::nullopt;
    try {
        P2pMessage out;
        out.id = parsed.at("id").get<std::string>();
        out.sdp = parsed.at("sdp").get<std::string>();
        out.time = parsed.at("t").get<int64_t>();
        out.nonce.assign(box.begin(), box.begin() + kIvSize);
        if (!IsHex(out.id, 32) || out.sdp.empty() || out.sdp.size() > kMaxSdp)
            return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool P2pReplayGuard::fresh(const P2pMessage& message, int64_t now) {
    if (message.time < now - kWindow || message.time > now + kWindow || m_seen.count(message.nonce))
        return false;
    if (m_seen.size() >= kMax)
        std::erase_if(m_seen, [&](const auto& entry) { return entry.second < now - kWindow; });
    // Only people with the code can fill this up. Better to refuse than to forget.
    if (m_seen.size() >= kMax)
        return false;
    m_seen.emplace(message.nonce, message.time);
    return true;
}
