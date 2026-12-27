#include "sync_session.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <random>
#include <system_error>
#include <thread>

#include "../core/port_mapping.h"
#include "../core/base64.h"
#include "../core/json_utils.h"
#include "../core/logging.h"
#include "../core/sha1.h"
#include "../core/string_utils.h"
#include "../core/test_mode.h"
#include "../core/utf.h"
#include "../network/room_code.h"

#ifdef _WIN32
#include <shlobj.h>
#endif

namespace {
// Random from the system, not from a seeded generator: one of these is a secret.
std::string generateId() {
    std::random_device random;
    const char* hex = "0123456789abcdef";
    std::string out;
    for (int i = 0; i < 32; ++i)
        out.push_back(hex[random() & 15u]);
    return out;
}

std::filesystem::path downloadsDir() {
    if (TestMode())
        return TestFolder("test-downloads");
#ifdef _WIN32
    PWSTR path = nullptr;
    if (SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &path) == S_OK && path) {
        std::filesystem::path dir(path);
        CoTaskMemFree(path);
        return dir;
    }
#endif
    if (const std::string home = EnvValue(L"HOME"); !home.empty())
        return PathFromUtf8(home);
    return std::filesystem::current_path();
}

// Where incoming files wait until the user accepts them.
std::filesystem::path incomingShareDir() {
    if (TestMode())
        return TestFolder("test-incoming");
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
    if (ec)
        return {};
    dir /= L"SyncPlay2-incoming"; // not the folder of 1.x, which cleans up its own
    std::filesystem::create_directories(dir, ec);
    return ec ? std::filesystem::path{} : dir;
}

// A crash can strand partial files; clear old ones (recent ones may belong to
// another running instance).
void removeOldPartialShares() {
    std::error_code ec;
    const std::filesystem::path dir = incomingShareDir();
    if (dir.empty())
        return;
    const auto cutoff = std::filesystem::file_time_type::clock::now() - std::chrono::hours(48);
    std::filesystem::directory_iterator it(dir, ec);
    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::error_code fileEc;
        const auto written = std::filesystem::last_write_time(it->path(), fileEc);
        if (!fileEc && it->path().extension() == L".part" && written < cutoff)
            std::filesystem::remove(it->path(), fileEc);
    }
}

// Reduce a peer-supplied file name to a bare, safe filename so an incoming share
// can never escape the Downloads directory via ".." traversal, path separators,
// or an absolute/drive-qualified path. Never trust the name off the wire.
std::string sanitizeShareFileName(const std::string& raw) {
    std::string name = Trim(raw);
    const size_t sep = name.find_last_of("/\\");
    if (sep != std::string::npos)
        name = name.substr(sep + 1);
    if (name.size() >= 2 && name[1] == ':')  // strip a leftover drive prefix like "C:"
        name = name.substr(2);
    name = Trim(name);
    if (name == "." || name == "..")
        return {};
    std::string out;
    out.reserve(name.size());
    for (char c : name) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            out.push_back('_');
        else
            out.push_back(c);
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' '))  // Windows strips these
        out.pop_back();
    return out;
}

// Where an accepted file goes: never over an existing one.
std::filesystem::path resolveSharePath(const std::string& name, const std::string& folder) {
    std::filesystem::path baseDir = folder.empty() ? downloadsDir() : PathFromUtf8(folder);
    if (!folder.empty()) {
        std::error_code created;
        std::filesystem::create_directories(baseDir, created);
    }
    if (baseDir.empty())
        return {};
    std::string safeName = sanitizeShareFileName(name);
    if (safeName.empty())
        safeName = "shared-file";
    const std::filesystem::path namePath = PathFromUtf8(safeName);
    std::error_code ec;
    std::filesystem::path candidate = baseDir / namePath;
    if (!std::filesystem::exists(candidate, ec))
        return candidate;

    for (int i = 1; i < 1000; ++i) {
        std::filesystem::path numbered = namePath.stem();
        numbered += L" (" + std::to_wstring(i) + L")";
        numbered += namePath.extension();
        candidate = baseDir / numbered;
        if (!std::filesystem::exists(candidate, ec))
            return candidate;
    }
    return baseDir / generateId();
}

bool moveFile(const std::filesystem::path& from, const std::filesystem::path& to) {
#ifdef _WIN32
    // COPY_ALLOWED: Downloads is often on a different drive from temp.
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_COPY_ALLOWED) != 0;
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
#endif
}
}

struct SyncSession::IncomingFile {
    std::ofstream stream;
    Sha1 sha1;
    int64_t size = 0;
    int totalChunks = 0;
    int chunks = 0;
    std::atomic<int64_t> received{0}; // the only part others may look at
    bool failed = false;
};

struct SyncSession::OutgoingFile {
    std::ifstream stream;
    Sha1 sha1;
    int64_t size = 0;
    int64_t read = 0;
    int totalChunks = 0;
    int chunks = 0;
    int chunkSize = 0;
    std::string id, code;
};

SyncSession::SyncSession(PlaybackController* player)
        : m_player(player),
          m_sync(player, SyncManager::Role::Host) {
    m_signalingClient.setRelayStateCallback([this](double time, bool playing, double speed,
                                                   uint64_t seq, double hostLatency) {
        onRelayState(time, playing, speed, seq, hostLatency);
    });
    m_signalingClient.setRelayChatCallback([this](const std::string& sender,
                                                  const std::string& text,
                                                  const std::string& id) {
        dispatchChat(sender, text, id);
    });
    m_signalingClient.setRelayReactionCallback([this](const std::string& emoji) {
        if (m_reactionCallback)
            m_reactionCallback(emoji);
    });
    m_signalingClient.setRelayOpenUrlCallback([this](const std::string& url, bool repeat) {
        // The host repeats its link whenever somebody joins; only newcomers
        // should be asked, not everyone already watching (or not interested).
        if (repeat && url == m_offeredUrl)
            return;
        m_offeredUrl = url;
        // Guests only; the UI shows a consent prompt before opening anything.
        if (!m_hostingSession && m_openUrlCallback)
            m_openUrlCallback(url);
    });
    m_signalingClient.setRelayIntentCallback([this](const std::string& action, double value) {
        onRelayIntent(action, value);
    });
    m_signalingClient.setRelayBufferingCallback([this](const std::string& sender, bool active) {
        onRelayBuffering(sender, active);
    });
    m_signalingClient.setPeerUpdateCallback([this](bool hostOnline, int guestCount,
                                                   const std::vector<std::string>& guestNames,
                                                   const std::string& hostName) {
        onRelayPeerUpdate(hostOnline, guestCount, guestNames, hostName);
    });
    m_signalingClient.setConnectionStateCallback([this]() {
        onConnectionStateChanged();
    });
    m_signalingClient.setRelayVoiceStartCallback([this]() {
        onRelayVoiceStartReceived();
    });
    m_signalingClient.setRelayVoiceStopCallback([this]() {
        onRelayVoiceStopReceived();
    });
    m_signalingClient.setRelayVoiceFrameCallback([this](const std::vector<uint8_t>& data) {
        onRelayVoiceFrameReceived(data);
    });
    m_signalingClient.setRelayFileCallback([this](int64_t size, double duration, const std::string& hash) {
        onRelayFileReceived(size, duration, hash);
    });
    m_signalingClient.setShareMetaCallback([this](const std::string& id, const std::string& name,
                                                  int64_t size, int totalChunks, const std::string& sender) {
        onShareMetaReceived(id, name, size, totalChunks, sender);
    });
    // Chunks go to the disk thread as they came: onMessage() takes "share_chunk" first.
    m_signalingClient.setShareDoneCallback([this](const std::string& id, const std::string& sha1) {
        onShareDoneReceived(id, sha1);
    });

    m_signalingClient.setJoinErrorCallback([this](const std::string& reason) {
        onJoinRejected(reason);
    });

    m_signalingClient.setMessageCallback([this](const std::string& type, const nlohmann::json& message) {
        return onMessage(type, message);
    });
    m_signalingClient.setVoiceCallback([this](const std::vector<uint8_t>& frame) { onVoiceFrame(frame); });
    m_selfKey = generateId();
    m_selfPid = PidFromKey(m_selfKey);
    m_signalingClient.setIdentity(m_selfPid, m_selfKey);
    m_signalingServer.setKnocksChanged([this]() {
        m_knocks.clear();
        for (const auto& knock : m_signalingServer.knocks())
            m_knocks.push_back({knock.pid, knock.name});
        if (m_eventsV2.knocks)
            m_eventsV2.knocks();
    });
    const auto wake = [wake = m_wake]() { wake->fire(); };
    m_signalingClient.setWake(wake);
    m_signalingServer.setWake(wake);
    m_tasks->setWake(wake);

    m_disk.post(removeOldPartialShares);
    updateStatus();
    updateFileVerification();
}

SyncSession::~SyncSession() {
    setWake(nullptr);
    m_shareProgressCallback = nullptr; // the UI behind it may already be gone
    m_browser.reset();
    closeRoads(); // before the server: guests may be arriving on them right now
    ReleasePortMapping(1500); // the app may be closing: do not leave the router's port open
    if (m_remoteSource)
        m_remoteSource->close();
    clearIncomingShares();
    m_disk.waitIdle(std::chrono::milliseconds(1000)); // lets go of the partial files
}

void SyncSession::setNickname(const std::string& nickname) {
    m_nickname = Trim(nickname);
    // Peers identify us by this in the roster ("X joined"), so keep the
    // server's copy in step — including renames mid-session.
    m_signalingClient.setDisplayName(m_nickname.empty() ? std::string("Guest") : m_nickname);
}

void SyncSession::setNetworkProxy(const std::string& url) {
    m_signalingClient.setProxy(url);
}

void SyncSession::setSignalingPort(int port) {
    m_signalingPort = port;
}

void SyncSession::setSessionPassword(const std::string& password) {
    m_sessionPassword = Trim(password);
}

void SyncSession::setSelectedInterfaceAddress(const std::string& address) {
    m_selectedInterfaceAddress = Trim(address);
    m_signalingServer.setPreferredInterface(m_selectedInterfaceAddress);
}

void SyncSession::setLocalFileInfo(int64_t size, double duration, const std::string& hash) {
    if (size <= 0 || hash.empty())
        return;
    if (m_localFile.hash != hash)
        m_sent.valid = false; // another film: its position says nothing about an action
    // Switching from a shared stream URL back to a local file ends the share.
    if (hash.rfind("url:", 0) != 0)
        m_currentShareUrl.clear();
    m_localFile.size = size;
    m_localFile.duration = duration;
    m_localFile.hash = hash;
    m_localFile.valid = true;
    updateFileVerification();
    sendFileInfoIfReady();
}

void SyncSession::setAllowGuestControl(bool enabled) {
    if (m_allowGuestControl == enabled)
        return;
    m_allowGuestControl = enabled;
    m_signalingServer.setGuestControl(enabled);
    dispatchStatus();
}

void SyncSession::startHostSession() {
    LogInfo("session") << "Starting host session on port " << m_signalingPort
                       << " interface "
                       << (m_selectedInterfaceAddress.empty() ? std::string("auto") : m_selectedInterfaceAddress)
                       << std::endl;
    // Leave whatever we were in first: joining elsewhere used to leave our own
    // server running, with its port still open.
    if (m_sessionActive || m_signalingServer.isRunning())
        disconnectSession();
    m_joinError.clear();
    // Leaving the last session forgot the shared link; if that stream is still
    // what we are playing, new guests need it.
    if (m_currentShareUrl.empty() && m_localFile.valid && m_localFile.hash.rfind("url:", 0) == 0)
        m_currentShareUrl = m_localFile.hash.substr(4);
    resetRoom();
    m_errorReason.clear();
    m_hostingSession = true;
    m_sessionActive = true;
    m_relayHostOnline = true;

    m_signalingServer.setPreferredInterface(m_selectedInterfaceAddress);
    // Windows reserves random blocks of ports for Hyper-V/WSL, sometimes including
    // ours, and another program may hold it. Links carry the port, so any will do;
    // 0 lets Windows pick one.
    const int wantedPort =
        m_signalingPort > 0 && m_signalingPort <= 65535 ? m_signalingPort : 49152;
    for (const int port : {wantedPort, 28252, 28253, 28254, 0}) {
        if (m_signalingServer.start(static_cast<uint16_t>(port)))
            break;
    }
    if (!m_signalingServer.isRunning()) {
        LogWarn("session") << "Host session failed; signaling server did not start" << std::endl;
        m_hostingSession = false;
        m_sessionActive = false;
        m_relayHostOnline = false;
        m_errorReason = "no_port";
        m_statusText = "Host failed";
        m_hintText = "Could not start host server. Check port/firewall/interface.";
        dispatchStatus();
        return;
    }
    if (m_signalingServer.port() != wantedPort)
        dispatchAction("Port " + std::to_string(wantedPort) + " is unavailable - using " +
                       std::to_string(m_signalingServer.port()));
    m_sessionCode = m_signalingServer.createSession(std::exchange(m_resumeCode, {}));
    m_passwordWorks = !m_sessionPassword.empty();
    if (!m_sessionPassword.empty())
        m_signalingServer.addAlias(m_sessionPassword, m_sessionCode);
    m_serverUrl = m_signalingServer.serverUrl();
    LogInfo("session") << "Host session created url " << m_serverUrl << std::endl; // never the code

    m_signalingServer.setGuestControl(m_allowGuestControl);

    m_signalingClient.setHostKey(m_signalingServer.hostKey(m_sessionCode));
    m_signalingClient.setKnock(false);
    m_signalingClient.connectToServer("ws://127.0.0.1:" + std::to_string(m_signalingServer.port()));
    m_signalingClient.joinSession(m_sessionCode, "host", "relay");
    m_sync.setRole(SyncManager::Role::Host);
    updateFilmOffer();
    openRoads();
    sendFileInfoIfReady();
    updateStatus();
}

void SyncSession::joinSession(const std::string& url, const std::string& code) {
    LogInfo("session") << "Joining session url " << Trim(url) << std::endl;
    // Copies: the arguments may alias state that disconnecting clears.
    const std::string address = Trim(url);
    beginJoin({{RoadKindOf(address), address, false}}, Trim(code), false);
}

void SyncSession::endSession() {
    if (m_hostingSession)
        m_signalingServer.sayGoodbye();
    disconnectSession();
}

void SyncSession::disconnectSession() {
    m_sessionActive = false; // first: disconnecting on purpose is not a failure
    m_signalingClient.disconnect();
    closeRoads();
    m_joinError.clear();
    m_errorReason.clear();
    if (m_signalingServer.isRunning())
        m_signalingServer.stop();
    m_hostingSession = false;
    m_sessionCode.clear();
    m_serverUrl.clear();
    resetRoom();
    m_currentShareUrl.clear();
    m_remoteFile.valid = false;
    m_fileVerified = false;
    m_fileVerificationMessage = "Waiting for peer file info";
    m_outgoingQueue.clear();
    m_outgoingShares.clear();
    clearIncomingShares();
    m_shareSendActive = false;
    updateStatus();
}

// Everything that belongs to one stay in one room.
void SyncSession::resetRoom() {
    m_offeredUrl.clear();
    m_appliedPauseTime = -1.0;
    m_relayHostOnline = false;
    m_relayGuestCount = 0;
    m_lastRemoteSeq = 0;
    m_lastRemoteTime = 0.0;
    m_lastRemoteAt = {};
    m_localStateSeq = 0;
    m_remotePlayingKnown = false;
    m_remoteSpeedKnown = false;
    m_localBuffering = false;
    m_bufferingPeers.clear();
    m_peerNames.clear();
    m_peerNamesKnown = false;
    resetV2();
}

void SyncSession::tick() {
    const double nowMs = SteadyNowMs();
    m_tasks->drain();
    m_signalingServer.pumpEvents();
    m_signalingClient.pumpEvents();

    const auto now = std::chrono::steady_clock::now();
    // Bounded per frame so a fast disk can't stall the UI; onShareSendTick
    // stops early when the network is behind.
    for (int i = 0; m_shareSendActive && i < 16; ++i) {
        if (!onShareSendTick())
            break;
    }
    reportShares();
    dropStalledShares();
    tickV2(nowMs);

    if (m_hostingSession && transportConnected()) {
        // Repeated while paused too, more slowly, so a guest that missed the pause
        // cannot play on forever. Not with nothing loaded: after "stop" the player
        // reports 0:00, which would pull every guest back to the start.
        const bool playing = m_player && m_player->isPlaying();
        const bool due = now - m_lastSend >= (playing ? m_sendInterval : m_pausedSendInterval);
        if (due && !nothingLoaded())
            sendStateNow();
    }
    m_lastTickMs = nowMs;
}

void SyncSession::notifyLocalAction() {
    if (!m_hostingSession || !m_player || m_stateBroadcastSuppressed)
        return;
    const Attribution who = describeLocalAction();
    if (who) {
        cancelCountdown(true);
        // Pressing play while we wait for somebody means: go on without them.
        if (m_holding && m_player->isPlaying() && SteadyNowMs() - m_holdSinceMs > 300.0)
            releaseHold(false);
    }
    sendState(who);
}

void SyncSession::sendControlIntent(const std::string& action, double value) {
    if (action.empty())
        return;
    if (!m_sessionActive || m_hostingSession)
        return;
    if (!m_signalingClient.isConnected() || !m_signalingClient.isJoined() || !std::isfinite(value))
        return;
    m_askedAction = action; // so that a 1.x host's answer is not shown as somebody else's doing
    m_askedUntilMs = SteadyNowMs() + 3000.0;
    m_signalingClient.sendRelayIntent(action, value);
}

void SyncSession::requestPlay() {
    sendControlIntent("play", 0.0);
}

void SyncSession::requestPause() {
    sendControlIntent("pause", 0.0);
}

void SyncSession::requestSeek(double time) {
    m_allowImmediateSeekUntil = std::chrono::steady_clock::now() + m_allowImmediateSeekWindow;
    sendControlIntent("seek", time);
}

void SyncSession::requestSeekDelta(double delta) {
    m_allowImmediateSeekUntil = std::chrono::steady_clock::now() + m_allowImmediateSeekWindow;
    sendControlIntent("seek_delta", delta);
}

void SyncSession::requestSpeed(double speed) {
    sendControlIntent("speed", speed);
}

bool SyncSession::sendChatMessage(const std::string& message, std::string* outId) {
    const std::string trimmed = Trim(message);
    if (trimmed.empty())
        return false;
    const std::string sender = m_nickname.empty() ? std::string("Guest") : m_nickname;
    if (!m_signalingClient.isConnected() || !m_signalingClient.isJoined())
        return false;
    // Message id: locally unique and stable across peers (sender + counter);
    // keys the message for future reply/reaction features.
    static uint64_t s_chatCounter = 0;
    const std::string id = sender + "-" + std::to_string(++s_chatCounter) + "-" +
                           std::to_string(m_localStateSeq);
    if (outId)
        *outId = id;
    m_signalingClient.sendRelayChat(sender, trimmed, id);
    return true;
}

bool SyncSession::sendSharedFile(const std::string& path, std::string* outShareId) {
    const std::string trimmed = Trim(path);
    if (trimmed.empty())
        return false;
    if (!m_signalingClient.isConnected() || !m_signalingClient.isJoined())
        return false;
    if (!transportConnected())
        return false; // nobody would receive it, yet it would show as "Sent"

    const std::filesystem::path filePath = PathFromUtf8(trimmed);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(filePath, ec))
        return false;
    const auto rawFileSize = std::filesystem::file_size(filePath, ec);
    if (ec || rawFileSize > static_cast<uintmax_t>(std::numeric_limits<int64_t>::max()))
        return false;
    const int64_t fileSize = static_cast<int64_t>(rawFileSize);
    if (fileSize <= 0)
        return false;
    if (fileSize > m_shareMaxBytes)
        return false;
    const int64_t totalChunks64 = (fileSize + m_shareChunkSize - 1) / m_shareChunkSize;
    if (totalChunks64 <= 0 || totalChunks64 > std::numeric_limits<int>::max())
        return false;

    OutgoingShare share;
    share.file = std::make_shared<OutgoingFile>();
    share.file->stream.open(filePath, std::ios::binary);
    if (!share.file->stream.is_open())
        return false;
    share.id = generateId();
    share.name = Utf8FromPath(filePath.filename());
    const std::string trimmedName = Trim(m_nickname);
    share.sender = trimmedName.empty() ? std::string("User") : trimmedName;
    share.size = fileSize;
    share.totalChunks = static_cast<int>(totalChunks64);
    share.file->size = fileSize;
    share.file->totalChunks = share.totalChunks;
    share.file->chunkSize = m_shareChunkSize;
    share.file->id = share.id;
    share.file->code = m_sessionCode;
    if (outShareId)
        *outShareId = share.id;

    m_outgoingShares[share.id] = share;
    m_outgoingQueue.push_back(share.id);
    m_signalingClient.sendShareMeta(share.id, share.name, share.size, share.totalChunks, share.sender);
    m_shareSendActive = true;
    readAhead(share.id);
    return true;
}

bool SyncSession::fileVerified() const {
    return m_fileVerified;
}

std::string SyncSession::fileVerificationMessage() const {
    return m_fileVerificationMessage;
}

std::vector<std::string> SyncSession::interfaceLabels() const {
    std::vector<std::string> labels;
    labels.push_back("Auto (best)");
    const auto interfaces = m_signalingServer.interfaces();
    for (const auto& iface : interfaces) {
        if (iface.name.empty())
            labels.push_back(iface.address);
        else
            labels.push_back(iface.name + " (" + iface.address + ")");
    }
    return labels;
}

std::vector<std::string> SyncSession::interfaceAddresses() const {
    std::vector<std::string> addresses;
    addresses.push_back(std::string());
    const auto interfaces = m_signalingServer.interfaces();
    for (const auto& iface : interfaces)
        addresses.push_back(iface.address);
    return addresses;
}

bool SyncSession::isHost() const {
    return m_hostingSession;
}

bool SyncSession::sessionActive() const {
    return m_sessionActive;
}

bool SyncSession::transportConnected() const {
    if (m_hostingSession)
        return m_relayGuestCount > 0;
    return m_relayHostOnline;
}

int SyncSession::guestCount() const {
    return m_relayGuestCount;
}

bool SyncSession::hostOnline() const {
    return m_relayHostOnline;
}

std::string SyncSession::transportState() const {
    return transportConnected() ? std::string("Connected") : std::string("Waiting");
}

double SyncSession::syncDriftSeconds() const {
    if (!m_player || m_hostingSession || m_lastRemoteSeq == 0)
        return 0.0;
    const double nowMs = SteadyNowMs();
    if (m_hostHead.valid() && m_myHead.valid() && m_player->isPlaying())
        return m_myHead.at(nowMs) - m_hostHead.at(nowMs);
    double remoteTime = m_lastRemoteTime;
    if (m_remotePlayingKnown && m_remotePlaying && m_lastRemoteAt.time_since_epoch().count() != 0) {
        const auto now = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double>(now - m_lastRemoteAt).count();
        remoteTime += elapsed * (m_remoteSpeedKnown ? m_remoteSpeed : 1.0);
    }
    return m_player->currentTime() - remoteTime;
}

std::string SyncSession::signalingState() const {
    return m_signalingClient.connectionState();
}

uint16_t SyncSession::hostPort() const {
    return m_hostingSession ? m_signalingServer.port() : 0;
}

std::string SyncSession::sessionCode() const {
    return m_sessionCode;
}

std::string SyncSession::serverUrl() const {
    return m_serverUrl;
}

std::string SyncSession::statusText() const {
    return m_statusText;
}

std::string SyncSession::hintText() const {
    return m_hintText;
}

void SyncSession::setChatCallback(ChatCallback cb) {
    m_chatCallback = std::move(cb);
}

void SyncSession::setOpenUrlCallback(OpenUrlCallback cb) {
    m_openUrlCallback = std::move(cb);
}

void SyncSession::shareOpenUrl(const std::string& url) {
    if (url.empty())
        return;
    m_currentShareUrl = url;
    if (!m_hostingSession)
        return;
    if (!m_signalingClient.isConnected() || !m_signalingClient.isJoined())
        return;
    if (m_relayGuestCount > 0)
        m_signalingClient.sendRelayOpenUrl(url);
}

void SyncSession::setStateBroadcastSuppressed(bool suppressed) {
    m_stateBroadcastSuppressed = suppressed;
}

void SyncSession::setLocalBuffering(bool buffering) {
    if (buffering == m_localBuffering)
        return;
    m_localBuffering = buffering;
    m_selfBufferingSince = buffering ? SteadyNowMs() : 0.0;
    markRoster();
    if (m_sessionActive && m_signalingClient.isConnected() && m_signalingClient.isJoined()) {
        const std::string sender = m_nickname.empty() ? std::string("Guest") : m_nickname;
        m_signalingClient.sendRelayBuffering(sender, buffering);
    }
    // Cache refilled: one clean catch-up seek to wherever the host is now
    // (no-op for the host or outside a session).
    if (!buffering)
        resyncToLastKnownState();
}

const std::vector<std::string>& SyncSession::bufferingPeers() const {
    return m_bufferingPeers;
}

void SyncSession::onRelayBuffering(const std::string& sender, bool active) {
    const auto it = std::find(m_bufferingPeers.begin(), m_bufferingPeers.end(), sender);
    if (active && it == m_bufferingPeers.end())
        m_bufferingPeers.push_back(sender);
    else if (!active && it != m_bufferingPeers.end())
        m_bufferingPeers.erase(it);
}

bool SyncSession::resyncToLastKnownState() {
    if (m_hostingSession || !m_sessionActive)
        return false;
    if (m_lastRemoteSeq == 0)
        return false;
    const bool playing = m_remotePlayingKnown && m_remotePlaying;
    const double speed = (m_remoteSpeedKnown && m_remoteSpeed > 0.0) ? m_remoteSpeed : 1.0;
    double time = m_lastRemoteTime;
    if (playing && m_lastRemoteAt.time_since_epoch().count() != 0) {
        // The host kept playing while we were loading; extrapolate its playhead.
        const double elapsed = std::chrono::duration<double>(
                std::chrono::steady_clock::now() - m_lastRemoteAt).count();
        time += std::clamp(elapsed, 0.0, 120.0) * speed;
    }
    m_sync.resetCorrection();
    m_sync.applyState(SyncState{time, playing, speed, m_lastRemoteSeq}, true);
    m_myHead.reset();
    m_appliedPauseTime = playing ? -1.0 : time;
    return true;
}

void SyncSession::setReactionCallback(ReactionCallback cb) {
    m_reactionCallback = std::move(cb);
}

bool SyncSession::sendReaction(const std::string& emoji) {
    if (emoji.empty())
        return false;
    if (!m_signalingClient.isConnected() || !m_signalingClient.isJoined())
        return false;
    m_signalingClient.sendRelayReaction(emoji);
    return true;
}

void SyncSession::setActionCallback(ActionCallback cb) {
    m_actionCallback = std::move(cb);
}

void SyncSession::setStatusCallback(StatusCallback cb) {
    m_statusCallback = std::move(cb);
}

void SyncSession::setShareProgressCallback(ShareProgressCallback cb) {
    m_shareProgressCallback = std::move(cb);
}

void SyncSession::onRelayState(double time, bool playing, double speed, uint64_t seq,
                               double hostLatency) {
    if (m_hostingSession)
        return;
    if (seq <= m_lastRemoteSeq)
        return;
    // Latency compensation: the host captured `time` before the message crossed
    // host->server->us. While playing, its playhead has already advanced by that
    // transit time, so target the extrapolated position instead of the stale one.
    // (Clamp: a wild latency estimate must never inject a big artificial seek.)
    if (playing) {
        const double transit = std::clamp(hostLatency + m_signalingClient.rttSeconds() * 0.5,
                                          0.0, 1.0);
        time += transit * (speed > 0.0 ? speed : 1.0);
    }
    m_lastRemoteSeq = seq;
    m_lastRemoteTime = time;
    m_lastRemoteAt = std::chrono::steady_clock::now();
    notifyRemoteStateChange(playing, speed);
    if (m_localBuffering) {
        // Our cache is starved; corrective seeks would flush it and re-buffer.
        // The state is recorded above — setLocalBuffering(false) catches up in
        // one seek when the cache refills.
        return;
    }
    SyncState s{time, playing, speed, seq};
    const auto now = std::chrono::steady_clock::now();
    const bool allowImmediate = (m_allowImmediateSeekUntil.time_since_epoch().count() != 0) &&
                                (now <= m_allowImmediateSeekUntil);
    // The paused host repeats itself. A seek may land a little off target (or
    // still be loading); seeking again on every repeat would never settle.
    if (!playing && !allowImmediate && m_player && !m_player->isPlaying() &&
        m_appliedPauseTime >= 0.0 && std::abs(time - m_appliedPauseTime) < 0.001 &&
        (m_player->isSeeking() || std::abs(time - m_player->currentTime()) < 1.0)) {
        m_player->setSpeed(speed);
        return;
    }
    m_sync.applyState(s, allowImmediate);
    m_appliedPauseTime = playing ? -1.0 : time;
    if (allowImmediate)
        m_allowImmediateSeekUntil = std::chrono::steady_clock::time_point{};
}

void SyncSession::onRelayPeerUpdate(bool hostOnline, int guestCount,
                                    const std::vector<std::string>& guestNames,
                                    const std::string& hostName) {
    const bool prevHost = m_relayHostOnline;
    const int prevGuest = m_relayGuestCount;
    // A host that (re)appears may be a fresh run counting from 1 again. Keeping
    // the old high-water mark would silently ignore everything it sends.
    if (!m_hostingSession && hostOnline && !prevHost)
        m_lastRemoteSeq = 0;
    m_relayHostOnline = hostOnline;
    m_relayGuestCount = guestCount;

    // Build the roster as seen from here: everyone except ourselves. The host
    // sees guests; a guest sees the host plus the other guests.
    const std::string self = m_nickname.empty() ? std::string("Guest") : m_nickname;
    std::vector<std::string> roster;
    bool selfSkipped = false;
    if (!m_hostingSession && hostOnline)
        roster.push_back(hostName.empty() ? std::string("Host") : hostName);
    for (const auto& name : guestNames) {
        const std::string label = name.empty() ? std::string("Guest") : name;
        // Our own entry appears in the guest list; drop exactly one match so a
        // peer that happens to share our nickname is still announced.
        if (!m_hostingSession && !selfSkipped && label == self) {
            selfSkipped = true;
            continue;
        }
        roster.push_back(label);
    }

    if (m_rosterFromHost) {
        // onRosterV2() has announced them already, and knows who only dropped for a moment.
    } else if (m_peerNamesKnown) {
        std::vector<std::string> remaining = m_peerNames;
        for (const auto& name : roster) {
            const auto it = std::find(remaining.begin(), remaining.end(), name);
            if (it != remaining.end())
                remaining.erase(it); // still present
            else
                dispatchAction(name + " joined");
        }
        for (const auto& gone : remaining)
            dispatchAction(gone + " left");
    } else if (!m_hostingSession && hostOnline && !prevHost) {
        // First roster as a guest: announce the host we just connected to.
        dispatchAction((hostName.empty() ? std::string("Host") : hostName) + " joined");
    }
    m_peerNames = roster;
    m_peerNamesKnown = true;
    if (!m_rosterFromHost) {
        m_hostName = hostName;
        m_roster.clear();
        for (size_t i = 0; i < roster.size(); ++i) {
            RosterEntry entry;
            entry.name = roster[i];
            entry.host = i == 0 && hostOnline && !m_hostingSession;
            m_roster.push_back(std::move(entry));
        }
    }
    markRoster();

    // A departed peer can't retract its "buffering" flag; we don't know which
    // nickname left, so drop them all rather than show a stale pill forever.
    if (guestCount < prevGuest || (!m_hostingSession && !hostOnline && prevHost))
        m_bufferingPeers.clear();

    if (m_hostingSession && m_relayGuestCount > 0) {
        sendFileInfoIfReady();
        if (guestCount > prevGuest) {
            // Late joiners need the shared stream URL before state makes sense.
            if (!m_currentShareUrl.empty())
                m_signalingClient.sendRelayOpenUrl(m_currentShareUrl, true);
            sendStateNow();
        }
    }

    updateStatus();
}

void SyncSession::onConnectionStateChanged() {
    // Never got in: say so and stop. Once inside, drops are retried instead
    // ("Reconnecting"), so these two states only ever mean a failed first try.
    if (m_sessionActive && !m_hostingSession) {
        const std::string state = m_signalingClient.connectionState();
        if (state == "Disconnected") {
            const std::string why = m_signalingClient.failReason();
            // Tried everything we saw on this network, and none of it was the room.
            failJoin(m_joinSearchMs > 0.0 && (why.empty() || why == "unreachable") ? "no_host" : why);
            return;
        }
        if (state == "Invalid URL") {
            failJoin("bad_url");
            return;
        }
    }
    if (m_remoteSource) {
        // Film data takes the same road as everything else, and waits while there is none.
        const auto link = m_hostingSession ? nullptr : m_signalingClient.link();
        if (link)
            m_remoteSource->setSender([weak = std::weak_ptr<Link>(link)](std::vector<uint8_t> request) {
                const auto to = weak.lock();
                return to && to->sendBinary(Link::Lane::Range, std::move(request));
            });
        else
            m_remoteSource->setSender(nullptr);
    }
    if (m_signalingClient.isJoined()) {
        if (m_browsingForJoin) {
            m_browsingForJoin = false;
            m_joinSearchMs = 0.0;
            if (!m_browsing)
                m_browser.reset();
        }
        if (m_localBuffering)
            m_signalingClient.sendRelayBuffering(selfName(), true);
    }
    if (!m_hostingSession && !m_signalingClient.isConnected()) {
        m_lastRemoteSeq = 0; // the host may have restarted while we were away
        for (RosterEntry& e : m_roster) // nobody tells us later that they stopped loading meanwhile
            e.buffering = false;
        markRoster();
    }
    // After an auto-reconnect the guests need fresh state to resync; pushing it
    // on every host-side connect is cheap and idempotent (sendStateNow guards).
    if (m_hostingSession && m_signalingClient.isConnected() && m_signalingClient.isJoined()) {
        sendFileInfoIfReady();
        sendStateNow();
    }
    updateStatus();
}

void SyncSession::onRelayIntent(const std::string& action, double value) {
    applyControlIntent(action, value);
}

void SyncSession::onRelayFileReceived(int64_t size, double duration, const std::string& hash) {
    if (m_hostingSession)
        return;
    m_remoteFile.size = size;
    m_remoteFile.duration = duration;
    m_remoteFile.hash = hash;
    m_remoteFile.valid = size > 0;
    updateFileVerification();
}

void SyncSession::onRelayVoiceStartReceived() {
    if (legacyCallPossible() && m_eventsV2.legacyCall)
        m_eventsV2.legacyCall(true);
}

void SyncSession::onRelayVoiceStopReceived() {
    if (m_eventsV2.legacyCall)
        m_eventsV2.legacyCall(false);
}

void SyncSession::onRelayVoiceFrameReceived(const std::vector<uint8_t>& data) {
    if (legacyCallPossible() && m_eventsV2.legacyVoice)
        m_eventsV2.legacyVoice(data);
}

void SyncSession::onShareMetaReceived(const std::string& id, const std::string& name, int64_t size, int totalChunks, const std::string& sender) {
    if (id.empty() || name.empty() || size <= 0 || totalChunks <= 0)
        return;
    if (size > m_shareMaxBytes)
        return;
    if (m_incomingShares.find(id) != m_incomingShares.end())
        return;
    const auto theirs = std::count_if(m_incomingShares.begin(), m_incomingShares.end(),
                                      [&](const auto& entry) { return entry.second.pid == m_sharePid; });
    if (theirs >= 8 || m_incomingShares.size() >= 64)
        return; // plenty for real use; stops a peer filling the disk
    int64_t unasked = size; // files arrive before anybody has said yes to them
    for (const auto& entry : m_incomingShares)
        unasked += entry.second.accepted ? 0 : entry.second.size;
    if (unasked > 2 * m_shareMaxBytes)
        return;
    const std::filesystem::path dir = incomingShareDir();
    if (dir.empty())
        return;
    // Our own random name: neither the peer's file name nor its id is trusted.
    const std::filesystem::path tempPath = dir / (generateId() + ".part");
    auto file = std::make_shared<IncomingFile>();
    file->size = size;
    file->totalChunks = totalChunks;
    m_disk.post([file, tempPath] {
        file->stream.open(tempPath, std::ios::binary);
        file->failed = !file->stream.is_open();
    });
    IncomingShare share;
    share.file = file;
    share.tempPath = tempPath;
    share.name = sanitizeShareFileName(name);
    if (share.name.empty())
        share.name = "shared-file";
    share.sender = Trim(sender).empty() ? std::string("Peer") : Trim(sender);
    TruncateUtf8(share.sender, 64);
    share.size = size;
    share.totalChunks = totalChunks;
    share.pid = m_sharePid;
    share.order = ++m_shareOrder;
    share.lastActivity = std::chrono::steady_clock::now();
    m_incomingShares[id] = share;
    if (m_shareProgressCallback)
        m_shareProgressCallback(id, share.name, share.sender, std::string(), share.size, 0,
                                false, false, false);
}

void SyncSession::onShareChunkReceived(const std::string& id, int index, std::string base64) {
    const auto it = m_incomingShares.find(id);
    if (it == m_incomingShares.end() || it->second.complete)
        return;
    it->second.lastActivity = std::chrono::steady_clock::now();
    if (m_disk.waiting() > 4096) { // the disk cannot follow; do not run out of memory instead
        failIncomingShare(id);
        return;
    }
    m_disk.post([file = it->second.file, id, index, base64 = std::move(base64), tasks = m_tasks, this] {
        if (file->failed)
            return; // told already
        const std::vector<uint8_t> data = Base64Decode(base64);
        const int64_t after = file->received + static_cast<int64_t>(data.size());
        if (!data.empty() && index == file->chunks && file->chunks < file->totalChunks &&
            after <= file->size &&
            file->stream.write(reinterpret_cast<const char*>(data.data()),
                               static_cast<std::streamsize>(data.size()))) {
            file->sha1.update(data.data(), data.size());
            ++file->chunks;
            file->received = after;
            return;
        }
        file->failed = true;
        // `this` is only used if the session is still there to run its tasks.
        tasks->push([this, id] { onShareFinished(id, false); });
    });
}

void SyncSession::onShareDoneReceived(const std::string& id, const std::string& sha1) {
    const auto it = m_incomingShares.find(id);
    if (it == m_incomingShares.end() || it->second.complete)
        return;
    m_disk.post([file = it->second.file, id, sha1, tasks = m_tasks, this] {
        if (file->failed)
            return;
        file->stream.close();
        const bool good = !file->stream.fail() && file->received == file->size &&
                          file->chunks == file->totalChunks &&
                          (sha1.empty() || Sha1Hex(file->sha1.finalize()) == sha1);
        file->failed = true; // nothing more is written
        tasks->push([this, id, good] { onShareFinished(id, good); });
    });
}

void SyncSession::onShareFinished(const std::string& id, bool good) {
    const auto it = m_incomingShares.find(id);
    if (it == m_incomingShares.end() || it->second.complete)
        return;
    if (!good) {
        failIncomingShare(id);
        return;
    }
    it->second.complete = true;
    if (it->second.accepted)
        finishIncomingShare(id);
}

// At most once per tick and file, however many chunks came.
void SyncSession::reportShares() {
    if (m_incomingShares.empty())
        return;
    std::vector<std::string> moved;
    for (auto& [id, share] : m_incomingShares) {
        const int64_t received = share.file->received;
        if (received != share.received) {
            share.received = received;
            moved.push_back(id);
        }
    }
    for (const auto& id : moved) {
        const auto it = m_incomingShares.find(id);
        if (it == m_incomingShares.end() || !m_shareProgressCallback)
            continue;
        const IncomingShare& share = it->second;
        m_shareProgressCallback(id, share.name, share.sender, std::string(), share.size,
                                share.received, false, false, false);
    }
}

std::vector<SyncSession::ShareOffer> SyncSession::pendingShareOffers() const {
    std::vector<std::pair<uint64_t, ShareOffer>> waiting;
    for (const auto& [id, share] : m_incomingShares) {
        if (!share.accepted)
            waiting.push_back({share.order, {id, share.name, share.sender, share.size, share.pid}});
    }
    std::sort(waiting.begin(), waiting.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<ShareOffer> offers;
    for (auto& entry : waiting)
        offers.push_back(std::move(entry.second));
    return offers;
}

void SyncSession::acceptShare(const std::string& id) {
    acceptShare(id, std::string());
}

void SyncSession::acceptShare(const std::string& id, const std::string& toFolder) {
    const auto it = m_incomingShares.find(id);
    if (it == m_incomingShares.end())
        return;
    it->second.accepted = true;
    it->second.folder = toFolder;
    if (it->second.complete)
        finishIncomingShare(id);
}

void SyncSession::declineShare(const std::string& id) {
    failIncomingShare(id); // later chunks for an unknown id are ignored
}

void SyncSession::finishIncomingShare(const std::string& id) {
    const auto it = m_incomingShares.find(id);
    if (it == m_incomingShares.end() || it->second.moving)
        return;
    it->second.moving = true;
    // The name is chosen now rather than at the start, and by one thread, so two transfers of
    // the same name cannot pick the same destination. Between drives this copies the file.
    m_disk.post([id, name = it->second.name, folder = it->second.folder,
                 from = it->second.tempPath, tasks = m_tasks, this] {
        const std::filesystem::path to = resolveSharePath(name, folder);
        const bool moved = !to.empty() && moveFile(from, to);
        tasks->push([this, id, path = moved ? Utf8FromPath(to) : std::string()] {
            onShareMoved(id, path);
        });
    });
}

void SyncSession::onShareMoved(const std::string& id, const std::string& path) {
    const auto it = m_incomingShares.find(id);
    if (it == m_incomingShares.end())
        return;
    if (path.empty()) {
        failIncomingShare(id);
        return;
    }
    const IncomingShare share = std::move(it->second);
    m_incomingShares.erase(it);
    if (m_shareProgressCallback)
        m_shareProgressCallback(id, share.name, share.sender, path, share.size, share.size, false,
                                true, false);
}

void SyncSession::failIncomingShare(const std::string& id) {
    auto it = m_incomingShares.find(id);
    if (it == m_incomingShares.end())
        return;

    const std::string shareId = id; // `id` may live inside the entry we erase
    const IncomingShare share = std::move(it->second);
    m_incomingShares.erase(it);
    m_disk.post([file = share.file, path = share.tempPath] {
        file->failed = true;
        file->stream.close();
        std::error_code ec;
        std::filesystem::remove(path, ec);
    });
    if (m_shareProgressCallback)
        m_shareProgressCallback(shareId, share.name, share.sender, std::string(), share.size,
                                share.received, false, false, true);
}

void SyncSession::dropStalledShares() {
    // The sender vanished mid-transfer; nothing else would ever end it.
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::string> stalled;
    for (const auto& [id, share] : m_incomingShares) {
        if (!share.complete && now - share.lastActivity > std::chrono::seconds(90))
            stalled.push_back(id);
    }
    for (const auto& id : stalled)
        failIncomingShare(id);
}

void SyncSession::clearIncomingShares() {
    std::vector<std::string> ids;
    for (const auto& entry : m_incomingShares)
        ids.push_back(entry.first);
    for (const auto& id : ids)
        failIncomingShare(id);
}

void SyncSession::onJoinRejected(const std::string& reason) {
    LogWarn("session") << "Join refused: " << reason << std::endl;
    // We had been inside and reconnected: the host has opened another room since.
    failJoin(reason == "unknown_code" && m_peerNamesKnown ? "new_room" : reason);
}

// The reason is for the app, which has its own words; the sentence is for the log and 1.x style
// callers.
void SyncSession::failJoin(const std::string& given) {
    static const struct { const char* reason; const char* sentence; } known[] = {
        {"unknown_code", "No session with that code. Check the code with the host."},
        {"no_host", "No open room has that code. Check it with the host, and that their room is open."},
        {"new_room", "The host started a new session. Ask for the new code or link."},
        {"too_many_attempts", "Too many wrong codes. Try again in 5 minutes."},
        {"removed", "The host removed you from the room."},
        {"declined", "The host did not let you in."},
        {"closed", "The host has closed the room."},
        {"newer_version", "This room needs a newer SyncPlay. Update it, then join again."},
        {"room_full", "This room is full."},
        {"no_board", "The internet could not be reached. Check your connection, then try again."},
        {"blocked", "The two networks do not allow a direct connection. Ask the host for an invite link instead."},
        {"bad_url", "That server address is not valid."},
        {"not_secure", "The other side could not prove that it is the right room, so the connection was closed."},
        {"unreachable", "Could not reach the host. Check the address, or ask for a new link."},
    };
    std::string reason = given;
    if (reason == "bad_address")
        reason = "bad_url";
    else if (reason == "tampered" || reason == "bad_message" || reason == "not_v2")
        reason = "not_secure";
    const auto* entry = std::find_if(std::begin(known), std::end(known),
                                     [&](const auto& k) { return reason == k.reason; });
    if (entry == std::end(known)) {
        LogWarn("session") << "Join failed: " << given << std::endl;
        entry = std::end(known) - 1;
    }
    endWithError(entry->sentence);
    m_errorReason = entry->reason;
}

void SyncSession::endWithError(const std::string& message) {
    disconnectSession();
    m_joinError = message;
    updateStatus();
    dispatchAction(m_joinError);
}

void SyncSession::readAhead(const std::string& id) {
    const auto it = m_outgoingShares.find(id);
    if (it == m_outgoingShares.end())
        return;
    OutgoingShare& share = it->second;
    if (share.reading || share.ended || share.failed || share.ready.size() >= 16)
        return;
    share.reading = true;
    m_disk.post([file = share.file, tasks = m_tasks, this] {
        std::deque<std::pair<std::string, int64_t>> ready;
        bool ended = false, failed = false;
        std::vector<uint8_t> chunk(static_cast<size_t>(file->chunkSize));
        for (int i = 0; i < 32 && !ended && !failed; ++i) {
            file->stream.read(reinterpret_cast<char*>(chunk.data()), file->chunkSize);
            const int64_t n = file->stream.gcount();
            // The size was announced; a file that grew or shrank since cannot be sent.
            if (n <= 0 || file->read + n > file->size || file->chunks >= file->totalChunks) {
                failed = true;
                break;
            }
            const std::vector<uint8_t> part(chunk.begin(), chunk.begin() + n);
            file->sha1.update(part.data(), part.size());
            ready.push_back({DumpJson({{"type", "share_chunk"}, {"code", file->code}, {"id", file->id},
                                       {"index", file->chunks}, {"data", Base64Encode(part)}}), n});
            file->read += n;
            ++file->chunks;
            if (file->read == file->size) {
                ended = true;
                ready.push_back({DumpJson({{"type", "share_done"}, {"code", file->code}, {"id", file->id},
                                           {"sha1", Sha1Hex(file->sha1.finalize())}}), 0});
            }
        }
        tasks->push([this, id = file->id, ready = std::move(ready), ended, failed]() mutable {
            const auto it = m_outgoingShares.find(id);
            if (it == m_outgoingShares.end())
                return;
            OutgoingShare& share = it->second;
            share.reading = false;
            share.ended = ended;
            share.failed = failed;
            for (auto& entry : ready)
                share.ready.push_back(std::move(entry));
        });
    });
}

bool SyncSession::onShareSendTick() {
    if (m_outgoingQueue.empty()) {
        m_shareSendActive = false;
        return false;
    }
    if (!m_signalingClient.isConnected() || !m_signalingClient.isJoined())
        return false;
    // Go no faster than the network: file data shares one connection with
    // playback state, so an unbounded backlog would hold sync up for minutes.
    if (m_signalingClient.sharePaused() || m_signalingClient.bufferedAmount() > 64 * 1024 ||
        m_signalingServer.shareBacklogBytes() > 1024 * 1024)
        return false;
    const std::string id = m_outgoingQueue.front();
    m_outgoingQueue.pop_front();
    const auto it = m_outgoingShares.find(id);
    if (it == m_outgoingShares.end())
        return true;
    OutgoingShare& share = it->second;
    if (share.ready.empty()) {
        if (!share.failed) { // the disk is behind
            readAhead(id);
            m_outgoingQueue.push_back(id);
            return false;
        }
        const OutgoingShare gone = std::move(share);
        m_outgoingShares.erase(it);
        if (m_shareProgressCallback)
            m_shareProgressCallback(gone.id, gone.name, gone.sender, std::string(), gone.size,
                                    gone.sent, true, false, true);
        return true;
    }
    if (!m_signalingClient.sendPayload(Link::Lane::Share, share.ready.front().first)) {
        m_outgoingQueue.push_front(id);
        return false;
    }
    share.sent += share.ready.front().second;
    share.ready.pop_front();
    const bool done = share.ended && share.ready.empty();
    const OutgoingShare now{nullptr, {}, false, false, false, share.id, share.name, share.sender,
                            share.size, share.sent, share.totalChunks};
    if (done)
        m_outgoingShares.erase(it);
    else
        m_outgoingQueue.push_back(id);
    readAhead(id);
    if (m_shareProgressCallback)
        m_shareProgressCallback(now.id, now.name, now.sender, std::string(), now.size, now.sent,
                                true, done, false);
    return true;
}

void SyncSession::updateStatus() {
    const std::string conn = m_signalingClient.connectionState();
    if (!m_sessionActive) {
        m_statusText = m_joinError.empty() ? "Idle" : "Could not join";
        m_hintText = m_joinError;
    } else if (conn == "Invalid URL") {
        m_statusText = "Idle";
        m_hintText = "Invalid server URL.";
    } else if (m_signalingClient.waitingAtDoor()) {
        m_statusText = "Waiting";
        m_hintText = "Waiting for the host to let you in.";
    } else if (conn == "Connecting") {
        m_statusText = "Connecting";
        m_hintText = "Connecting to server...";
    } else if (conn == "Reconnecting") {
        m_statusText = "Reconnecting";
        m_hintText = "Connection lost. Reconnecting...";
    } else if (m_joinSearchMs > 0.0 && !m_signalingClient.busy()) {
        m_statusText = "Connecting";
        m_hintText = "Looking for the room...";
    } else if (conn == "Disconnected") {
        m_statusText = "Disconnected";
        m_hintText = "Could not reach server.";
    } else if (!m_signalingClient.isJoined()) {
        m_statusText = "Joining";
        m_hintText = "Joining session...";
    } else if (m_hostingSession) {
        m_statusText = m_relayGuestCount > 0 ? std::string("Hosting - Connected")
                                             : std::string("Hosting - Waiting");
        m_hintText = m_relayGuestCount > 0 ? std::string() : std::string("Waiting for guest...");
    } else {
        m_statusText = transportConnected() ? std::string("Connected")
                                            : std::string("Waiting");
        m_hintText = transportConnected() ? std::string() : std::string("Waiting for host...");
    }
    dispatchStatus();
}

void SyncSession::sendStateNow() {
    sendState({});
}

void SyncSession::applyControlIntent(const std::string& action, double value, const std::string& pid) {
    if (!m_player)
        return;
    if (!m_hostingSession)
        return;
    if (!m_allowGuestControl)
        return;
    if (!m_localFile.valid || !std::isfinite(value))
        return;

    const std::string act = ToLower(Trim(action));
    Attribution who{pid, nameOf(pid), act, value};
    if (act != "play" && act != "pause" && act != "seek" && act != "seek_delta" && act != "speed")
        return;
    cancelCountdown(true);
    // Seeks are not broadcast here: the player still reports the old position
    // until the seek lands, and the app calls notifyLocalAction() then.
    if (act == "seek" || act == "seek_delta") {
        double target = std::max(0.0, act == "seek" ? value : m_player->currentTime() + value);
        if (m_player->duration() > 0.0)
            target = std::min(target, m_player->duration());
        who.act = "seek";
        who.value = target;
        who.untilMs = SteadyNowMs() + 5000.0;
        m_pendingSeek = who;
        announceAction(pid, who.name, "seek", target);
        m_player->seek(target);
        return;
    }
    if (act == "play") {
        who.value = 0.0;
        if (m_holding)
            releaseHold(false);
        m_player->play();
    } else if (act == "pause") {
        who.value = 0.0;
        if (m_holding) { // stays paused, but now because somebody wants it
            m_holding = false;
            if (m_eventsV2.waitingFor)
                m_eventsV2.waitingFor(std::string(), 0);
        }
        m_player->pause();
    } else {
        who.value = std::clamp(value, 0.25, 4.0);
        m_player->setSpeed(who.value);
    }
    announceAction(pid, who.name, act, who.value);
    sendState(who);
}

void SyncSession::updateFileVerification() {
    if (m_hostingSession) {
        if (!m_localFile.valid) {
            m_fileVerified = false;
            m_fileVerificationMessage = "Local file not loaded";
        } else {
            m_fileVerified = true;
            m_fileVerificationMessage = "Host file ready";
        }
        dispatchStatus();
        return;
    }
    if (!m_localFile.valid) {
        m_fileVerified = false;
        m_fileVerificationMessage = "Local file not loaded";
    } else if (!m_remoteFile.valid) {
        m_fileVerified = false;
        m_fileVerificationMessage = "Waiting for peer file info";
    } else {
        const bool sizeMatch = m_localFile.size == m_remoteFile.size;
        const bool hashMatch = !m_localFile.hash.empty() && m_localFile.hash == m_remoteFile.hash;
        bool durationMatch = true;
        if (m_localFile.duration > 0.0 && m_remoteFile.duration > 0.0)
            durationMatch = std::abs(m_localFile.duration - m_remoteFile.duration) < 0.5;
        if (sizeMatch && hashMatch && durationMatch) {
            m_fileVerified = true;
            m_fileVerificationMessage = "Files match";
        } else {
            m_fileVerified = false;
            m_fileVerificationMessage = "File mismatch";
        }
    }
    dispatchStatus();
}

void SyncSession::sendFileInfoIfReady() {
    if (!m_hostingSession || m_relayGuestCount <= 0)
        return;
    if (!m_signalingClient.isConnected() || !m_signalingClient.isJoined())
        return;
    if (!m_localFile.valid && !m_filmAnnounced)
        return;
    nlohmann::json j{{"type", "file"}, {"code", m_sessionCode}};
    j["size"] = m_localFile.valid ? static_cast<long long>(m_localFile.size) : 0LL;
    j["duration"] = m_localFile.valid ? m_localFile.duration : 0.0;
    j["hash"] = m_localFile.valid ? m_localFile.hash : std::string();
    if (m_localFile.valid && !m_localTitle.empty())
        j["name"] = m_localTitle;
    if (!m_offeredStream.empty())
        j["stream"] = m_offeredStream;
    // Size 0 = the host closed the film. The server gives that to 2.x peers only; 1.x ones
    // never heard of it and would call it a mismatch.
    m_filmAnnounced = m_localFile.valid;
    m_signalingClient.sendMessage(j, Link::Lane::Control);
}

void SyncSession::dispatchChat(const std::string& sender, const std::string& text,
                               const std::string& id) {
    if (m_eventsV2.chat) {
        ChatMessage message;
        message.id = id;
        message.sender = sender;
        message.text = text;
        const size_t colon = text.find(": ");
        if (sender.empty() && colon != std::string::npos && colon > 0 && colon <= 64) {
            // Before 1.2 the name was part of the text.
            message.sender = text.substr(0, colon);
            message.text = text.substr(colon + 2);
        }
        m_eventsV2.chat(message);
    } else if (m_chatCallback) {
        m_chatCallback(sender, text, id);
    }
}

void SyncSession::dispatchAction(const std::string& message) {
    if (m_actionCallback)
        m_actionCallback(message);
}

void SyncSession::dispatchStatus() {
    if (m_statusCallback)
        m_statusCallback();
}

// From a 1.x host, which does not say who did it.
void SyncSession::notifyRemoteStateChange(bool playing, double speed) {
    const auto tell = [this](const char* action, double value) {
        if (m_eventsV2.action && m_askedAction == action && SteadyNowMs() < m_askedUntilMs) {
            m_askedAction.clear();
            return; // the answer to our own request
        }
        announceAction({}, m_relayGuestCount <= 1 ? m_hostName : std::string(), action, value);
    };
    if (!m_remotePlayingKnown) {
        m_remotePlayingKnown = true;
        m_remotePlaying = playing;
    } else if (playing != m_remotePlaying) {
        m_remotePlaying = playing;
        tell(playing ? "play" : "pause", 0.0);
    }

    if (!m_remoteSpeedKnown) {
        m_remoteSpeedKnown = true;
        m_remoteSpeed = speed;
    } else if (std::abs(speed - m_remoteSpeed) > 0.001) {
        m_remoteSpeed = speed;
        tell("speed", speed);
    }
}

std::string SyncSession::formatBytes(int64_t bytes) const {
    const double kb = 1024.0;
    const double mb = kb * 1024.0;
    const double gb = mb * 1024.0;
    char buf[64];
    if (bytes >= static_cast<int64_t>(gb)) {
        std::snprintf(buf, sizeof(buf), "%.1f GB", bytes / gb);
        return buf;
    }
    if (bytes >= static_cast<int64_t>(mb)) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", bytes / mb);
        return buf;
    }
    if (bytes >= static_cast<int64_t>(kb)) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", bytes / kb);
        return buf;
    }
    std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    return buf;
}
