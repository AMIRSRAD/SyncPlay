// How two ends meet:
//   guest: offer on the host's topic, again every few seconds until answered
//   host:  answer on that guest's own topic, again whenever the offer is repeated
// Each box carries the sender's whole current description, so a lost box costs only time and
// addresses found late simply come with the next box.
#include "p2p_link.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <set>

#include "../core/logging.h"
#include "../core/test_mode.h"
#include "p2p_box.h"
#include "worker_loop.h"

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

std::vector<std::string> defaultStunServers() {
    // Cloudflare documents its server as free and unlimited, on two ports in case one is blocked.
    // Google's is the usual default of WebRTC programs, without published terms. Only the first
    // that answers is used.
    return {"stun:stun.cloudflare.com:3478", "stun:stun.l.google.com:19302",
            "stun:stun.cloudflare.com:53"};
}

namespace {

constexpr const char* kChannelName = "syncplay2";
constexpr size_t kMaxHalfOpen = 16;
constexpr auto kFirstBoxAfter = 700ms; // do not wait longer than this for slow STUN servers
// Once both know the way, getting through the routers takes a second or two, or never works.
constexpr std::chrono::milliseconds kGetThrough = 8s;

// ---------------------------------------------------------------- choosing a STUN server

bool StunAnswers(const sockaddr* to, int size) {
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return false;
    const DWORD wait = 500;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof(wait));
    // Binding request (RFC 8489): type, length 0, magic cookie, transaction id.
    std::string request("\x00\x01\x00\x00\x21\x12\xA4\x42", 8);
    const Bytes id = RandomBytes(12);
    request.append(id.begin(), id.end());
    bool good = false;
    for (int i = 0; i < 3 && !good; ++i) {
        sendto(s, request.data(), static_cast<int>(request.size()), 0, to, size);
        char reply[600];
        const int got = recv(s, reply, sizeof(reply), 0);
        good = got >= 20 && reply[0] == 1 && reply[1] == 1 &&
               request.compare(4, 16, reply + 4, 16) == 0;
    }
    closesocket(s);
    return good;
}

// "address:port" of the server if it answers, else empty. Blocks.
std::string AskStun(std::string server) {
    if (server.rfind("stun:", 0) == 0)
        server.erase(0, 5);
    const size_t colon = server.rfind(':');
    const std::string host = server.substr(0, colon);
    const std::string port = colon == std::string::npos ? "3478" : server.substr(colon + 1);
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return {};
    std::string out;
    addrinfo hints{}, *list = nullptr;
    hints.ai_family = AF_INET; // IPv6 addresses are public already and need no STUN
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &list) == 0 && list &&
        StunAnswers(list->ai_addr, static_cast<int>(list->ai_addrlen))) {
        char text[INET_ADDRSTRLEN]{};
        const auto* in = reinterpret_cast<const sockaddr_in*>(list->ai_addr);
        inet_ntop(AF_INET, &in->sin_addr, text, sizeof(text));
        out = std::string(text) + ':' + std::to_string(ntohs(in->sin_port));
    }
    if (list)
        freeaddrinfo(list);
    WSACleanup();
    return out;
}

// libjuice asks a single STUN server, picked at random, and resolves names on a thread that its
// destructor waits for. So ask all of them here first, use whichever answers, and give it to
// libjuice as a number. Shared by everything in the process; the answer is kept for a while.
class StunFinder : public std::enable_shared_from_this<StunFinder> {
public:
    using Found = std::function<void()>;

    static std::shared_ptr<StunFinder> instance() {
        static const auto finder = std::make_shared<StunFinder>();
        return finder;
    }

    // "address:port" of a server known to work, or empty.
    std::string best() {
        std::lock_guard<std::mutex> lock(m_mutex);
        return Clock::now() - m_foundAt < 10min ? m_best : std::string();
    }

    // Looks again unless the last answer is recent. `found` runs on some thread, maybe never.
    void refresh(const std::vector<std::string>& servers, Found found) {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto now = Clock::now();
        if (!m_best.empty() && now - m_foundAt < 2min)
            return;
        if (found)
            m_waiting.push_back(std::move(found));
        if (now - m_startedAt < 3s)
            return; // still being asked
        m_startedAt = now;
        const uint64_t round = ++m_round;
        for (const std::string& server : servers)
            std::thread([self = shared_from_this(), server, round] { self->ask(server, round); }).detach();
    }

private:
    void ask(const std::string& server, uint64_t round) {
        if (const std::string address = AskStun(server); !address.empty())
            found(round, address);
    }

    void found(uint64_t round, const std::string& address) {
        std::vector<Found> waiting;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (round == m_foundRound)
                return; // the first answer is the nearest server
            m_foundRound = round;
            m_best = address;
            m_foundAt = Clock::now();
            waiting.swap(m_waiting);
        }
        for (const Found& fn : waiting)
            fn();
    }

    std::mutex m_mutex;
    std::string m_best;
    Clock::time_point m_foundAt{};
    Clock::time_point m_startedAt{};
    uint64_t m_round = 0;
    uint64_t m_foundRound = 0;
    std::vector<Found> m_waiting;
};

// ---------------------------------------------------------------- one connection being made

struct Attempt {
    std::shared_ptr<rtc::PeerConnection> pc;
    std::shared_ptr<rtc::DataChannel> channel;
    Clock::time_point started = Clock::now();
    bool gathered = false;
    bool described = false; // our description has been sent at least once
    bool hasStun = false;   // knew a server to ask for our outside address
    std::string sentSdp;
    std::set<std::string> remoteCandidates;

    void drop() {
        // The library's threads may be in our callbacks; these calls wait for them.
        if (channel) {
            channel->resetCallbacks();
            try {
                channel->close();
            } catch (const std::exception&) {
            }
        }
        if (pc) {
            pc->resetCallbacks();
            pc->close();
        }
        channel.reset();
        pc.reset();
    }

    // For the new owner: nothing of ours is called any more, and nothing received is lost
    // (resetCallbacks() would also forget that the channel is open).
    void release() {
        channel->onOpen(nullptr);
        channel->onClosed(nullptr);
        pc->onStateChange(nullptr);
        pc->onGatheringStateChange(nullptr);
        pc->onDataChannel(nullptr);
    }

    std::string currentSdp() const {
        const auto description = pc->localDescription();
        return description ? std::string(*description) : std::string();
    }

    void addCandidates(const rtc::Description& description) {
        for (rtc::Candidate candidate : description.candidates()) {
            // Numbers only: nobody gets to make us look up names.
            if (remoteCandidates.size() >= 40 || !candidate.resolve(rtc::Candidate::ResolveMode::Simple))
                continue;
            if (remoteCandidates.insert(candidate.candidate()).second)
                pc->addRemoteCandidate(candidate);
        }
    }

    void setRemote(std::string sdp, rtc::Description::Type type) {
        // More addresses may come with a later box, whatever this one says.
        if (const size_t end = sdp.find("a=end-of-candidates"); end != std::string::npos)
            sdp.erase(end, std::min(sdp.find('\n', end), sdp.size() - 1) - end + 1);
        rtc::Description description(sdp, type);
        rtc::Description bare = description;
        bare.extractCandidates();
        pc->setRemoteDescription(std::move(bare));
        addCandidates(description);
    }
};

// What host and guest have in common. Everything runs on `loop`.
struct LinkBase : std::enable_shared_from_this<LinkBase> {
    std::string code;
    P2pOptions options;
    P2pSecrets secrets;
    std::shared_ptr<Rendezvous> board;
    std::atomic<bool> started{false};
    std::atomic<bool> closed{false};

    LinkBase(std::string roomCode, P2pOptions o) : code(std::move(roomCode)), options(std::move(o)) {
        if (TestMode()) {
            std::erase_if(options.stunServers, [](const std::string& s) { return s.rfind("stun:127.0.0.1:", 0) != 0; });
            options.bindAddress = "127.0.0.1";
        }
        board = options.board ? options.board : makePublicRendezvous();
    }
    virtual ~LinkBase() { WipeMemory(code.data(), code.size()); }

    template <typename Fn>
    void later(Fn fn, std::chrono::milliseconds delay = 0ms) {
        loop.post(guarded(std::move(fn)), delay);
    }
    // A function any thread may call, that runs fn here unless this object is gone by then.
    template <typename Fn>
    std::function<void()> onLoop(Fn fn) {
        return [handle = loop.handle(), task = guarded(std::move(fn))] { handle.post(task); };
    }

    rtc::Configuration configuration() const {
        rtc::Configuration config;
        config.maxMessageSize = kP2pMaxMessageSize;
        if (!options.bindAddress.empty())
            config.bindAddress = options.bindAddress;
        if (!options.stunServers.empty()) {
            const std::string best = StunFinder::instance()->best();
            if (const size_t colon = best.rfind(':'); colon != std::string::npos)
                config.iceServers.emplace_back(best.substr(0, colon),
                                               static_cast<uint16_t>(std::stoi(best.substr(colon + 1))));
        }
        return config;
    }

    template <typename Ready>
    void watchGathering(const std::shared_ptr<rtc::PeerConnection>& pc, Ready ready) {
        pc->onGatheringStateChange([done = onLoop(std::move(ready))](rtc::PeerConnection::GatheringState s) {
            if (s == rtc::PeerConnection::GatheringState::Complete)
                done();
        });
    }

    void shutDown() {
        closed = true;
        loop.stop();
        // Its thread is gone, or we are on it: no task runs beside this.
        cleanUp();
        board.reset();
    }
    virtual void cleanUp() = 0;

    WorkerLoop loop; // last member: stops before the others go

private:
    template <typename Fn>
    std::function<void()> guarded(Fn fn) {
        return [weak = weak_from_this(), fn = std::move(fn)] {
            if (const auto self = weak.lock(); self && !self->closed)
                fn();
        };
    }
};

} // namespace

bool stunServerAnswers(const std::string& server) {
    return !AskStun(server).empty();
}

// ---------------------------------------------------------------- host

struct P2pHost::Impl : LinkBase {
    using LinkBase::LinkBase;

    std::function<void(Status, std::string)> onStatus;
    std::function<void(std::shared_ptr<rtc::PeerConnection>, std::shared_ptr<rtc::DataChannel>)> onGuest;

    P2pReplayGuard guard;
    std::map<std::string, Attempt> attempts;
    std::map<std::string, Clock::time_point> done; // joined or given up; late repeats are ignored
    std::deque<Clock::time_point> recent;
    Status status = Status::Connecting;
    bool reported = false;
    Clock::time_point downSince = Clock::now();

    void run() {
        report(Status::Connecting, "");
        if (closed)
            return;
        secrets = P2pSecrets::fromCode(code);
        if (!options.stunServers.empty())
            StunFinder::instance()->refresh(options.stunServers, nullptr);
        std::weak_ptr<LinkBase> weak = weak_from_this();
        board->open(secrets.topic, [this, weak, handle = loop.handle()](const std::string& box) {
            handle.post([this, weak, box] {
                if (const auto self = weak.lock(); self && !closed)
                    onBox(box);
            });
        });
        downSince = Clock::now();
        watchBoard();
    }

    void report(Status next, const char* reason) {
        if (reported && status == next)
            return;
        reported = true;
        status = next;
        if (const auto cb = onStatus)
            cb(next, reason);
    }

    void watchBoard() {
        const auto now = Clock::now();
        if (board->connected()) {
            downSince = now;
            report(Status::Ready, "");
        } else if (now - downSince > std::chrono::milliseconds(options.timeoutMs)) {
            report(Status::Failed, "no_board");
        } else if (status == Status::Ready && now - downSince > 5s) {
            report(Status::Connecting, ""); // short gaps are nobody's business
        }
        if (!closed)
            later([this] { watchBoard(); }, status == Status::Ready ? 3000ms : 250ms);
    }

    void onBox(const std::string& box) {
        const auto offer = OpenP2pBox(secrets.offerKey, box);
        if (!offer || !guard.fresh(*offer, std::time(nullptr)))
            return;
        if (const auto known = attempts.find(offer->id); known != attempts.end()) {
            // Our answer got lost, or they found more addresses since.
            try {
                known->second.addCandidates(rtc::Description(offer->sdp, rtc::Description::Type::Offer));
            } catch (const std::exception& e) {
                LogDebug("p2p") << "Bad repeated offer: " << e.what() << std::endl;
            }
            if (known->second.described)
                sendAnswer(offer->id, true);
            return;
        }
        if (done.count(offer->id))
            return;
        const auto now = Clock::now();
        while (!recent.empty() && now - recent.front() > 1min)
            recent.pop_front();
        // Whoever is turned away here asks again in a few seconds.
        if (static_cast<int>(recent.size()) >= options.maxGuestsPerMinute || attempts.size() >= kMaxHalfOpen) {
            LogWarn("p2p") << "Too many people joining at once; ignoring one for now" << std::endl;
            return;
        }
        recent.push_back(now);
        answer(offer->id, offer->sdp);
    }

    void answer(const std::string& id, const std::string& sdp) {
        if (!options.stunServers.empty())
            StunFinder::instance()->refresh(options.stunServers, nullptr);
        Attempt& a = attempts[id];
        try {
            a.pc = std::make_shared<rtc::PeerConnection>(configuration());
            watchGathering(a.pc, [this, id] {
                if (const auto it = attempts.find(id); it != attempts.end()) {
                    it->second.gathered = true;
                    sendAnswer(id, false);
                }
            });
            a.pc->onStateChange([gone = onLoop([this, id] { finish(id, "connection failed"); })](rtc::PeerConnection::State s) {
                if (s == rtc::PeerConnection::State::Failed || s == rtc::PeerConnection::State::Closed)
                    gone();
            });
            std::weak_ptr<LinkBase> weak = weak_from_this();
            a.pc->onDataChannel([this, id, weak, handle = loop.handle()](std::shared_ptr<rtc::DataChannel> channel) {
                // Runs on a library thread. The channel says it is open right after this returns.
                std::weak_ptr<rtc::DataChannel> weakChannel = channel;
                channel->onOpen([this, id, weak, handle] {
                    handle.post([this, id, weak] {
                        if (const auto self = weak.lock(); self && !closed)
                            opened(id);
                    });
                });
                handle.post([this, id, weak, channel] {
                    if (const auto self = weak.lock(); self && !closed)
                        incoming(id, channel);
                });
            });
            a.setRemote(sdp, rtc::Description::Type::Offer);
        } catch (const std::exception& e) {
            LogDebug("p2p") << "Offer refused: " << e.what() << std::endl;
            return finish(id, "bad offer");
        }
        later([this, id] { sendAnswer(id, false); }, kFirstBoxAfter);
        later([this, id] { finish(id, "timeout"); }, std::chrono::milliseconds(options.timeoutMs));
    }

    void incoming(const std::string& id, const std::shared_ptr<rtc::DataChannel>& channel) {
        const auto it = attempts.find(id);
        if (it == attempts.end() || it->second.channel || channel->label() != kChannelName) {
            channel->resetCallbacks();
            channel->close();
            return;
        }
        it->second.channel = channel;
        opened(id); // unless onOpen is still to come
    }

    void sendAnswer(const std::string& id, bool again) {
        const auto it = attempts.find(id);
        if (it == attempts.end() || !it->second.pc)
            return;
        Attempt& a = it->second;
        const std::string sdp = a.currentSdp();
        if (sdp.empty() || (!again && sdp == a.sentSdp))
            return;
        a.described = true;
        a.sentSdp = sdp;
        board->publish(secrets.replyTopic(id), SealP2pBox(secrets.answerKey, {id, sdp, 0, {}}));
    }

    void opened(const std::string& id) {
        const auto it = attempts.find(id);
        if (it == attempts.end() || !it->second.channel || !it->second.channel->isOpen())
            return;
        Attempt a = std::move(it->second);
        attempts.erase(it);
        remember(id);
        a.release();
        LogInfo("p2p") << "A guest connected directly after "
                       << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - a.started).count()
                       << " ms" << std::endl;
        if (const auto cb = onGuest)
            cb(std::move(a.pc), std::move(a.channel));
        else
            a.drop();
    }

    void finish(const std::string& id, const char* why) {
        const auto it = attempts.find(id);
        if (it == attempts.end())
            return;
        LogInfo("p2p") << "A guest did not get through: " << why << std::endl;
        Attempt a = std::move(it->second);
        attempts.erase(it);
        remember(id);
        a.drop();
    }

    void remember(const std::string& id) {
        const auto now = Clock::now();
        std::erase_if(done, [&](const auto& e) { return now - e.second > 5min; });
        done[id] = now;
    }

    void cleanUp() override {
        if (!secrets.topic.empty() && board)
            board->close(secrets.topic);
        for (auto& [id, attempt] : attempts)
            attempt.drop();
        attempts.clear();
    }
};

P2pHost::P2pHost(std::string roomCode, P2pOptions options)
        : m(std::make_shared<Impl>(std::move(roomCode), std::move(options))) {}

P2pHost::~P2pHost() {
    m->shutDown();
}

void P2pHost::onStatus(std::function<void(Status, std::string)> cb) {
    m->onStatus = std::move(cb);
}

void P2pHost::onGuest(std::function<void(std::shared_ptr<rtc::PeerConnection>,
                                         std::shared_ptr<rtc::DataChannel>)> cb) {
    m->onGuest = std::move(cb);
}

void P2pHost::start() {
    if (!m->started.exchange(true))
        m->later([impl = m.get()] { impl->run(); });
}

// ---------------------------------------------------------------- guest

struct P2pGuest::Impl : LinkBase {
    using LinkBase::LinkBase;

    std::function<void(std::shared_ptr<rtc::PeerConnection>, std::shared_ptr<rtc::DataChannel>)> onOpen;
    std::function<void(std::string)> onFailed;

    Attempt attempt;
    std::string id; // of the current attempt
    std::string replyTopic;
    bool boardSeen = false;
    bool answeredOnce = false;
    bool answered = false; // the current attempt
    bool finished = false;
    bool begun = false;
    bool retried = false;
    int offersSent = 0;
    Clock::time_point deadline{};
    Clock::time_point stunPatience{};

    void run() {
        deadline = Clock::now() + std::chrono::milliseconds(options.timeoutMs);
        secrets = P2pSecrets::fromCode(code);
        watchTime();
        if (options.stunServers.empty() || !StunFinder::instance()->best().empty())
            return begin();
        // Without STUN only people at home could be reached, so give it a moment to answer; and
        // there is no hurry while no meeting server is connected either (slow name lookups).
        stunPatience = Clock::now() + 1500ms;
        board->start();
        StunFinder::instance()->refresh(options.stunServers, onLoop([this] {
            if (!begun || (!attempt.hasStun && !answered))
                begin();
        }));
        waitForStun();
    }

    std::chrono::milliseconds patience() const {
        return std::min(kGetThrough, std::chrono::milliseconds(options.timeoutMs));
    }

    void waitForStun() {
        if (begun || finished)
            return;
        if (Clock::now() >= stunPatience && board->connected())
            return begin();
        later([this] { waitForStun(); }, 100ms);
    }

    void begin() {
        if (finished)
            return;
        begun = true;
        offersSent = 0;
        answered = false;
        if (!replyTopic.empty())
            board->close(replyTopic);
        attempt.drop();
        attempt = Attempt();
        attempt.hasStun = !options.stunServers.empty() && !StunFinder::instance()->best().empty();
        const Bytes random = RandomBytes(16);
        id.clear();
        for (uint8_t b : random) {
            id += "0123456789abcdef"[b >> 4];
            id += "0123456789abcdef"[b & 15];
        }
        const std::string current = id;
        replyTopic = secrets.replyTopic(id);
        std::weak_ptr<LinkBase> weak = weak_from_this();
        board->open(replyTopic, [this, weak, current, handle = loop.handle()](const std::string& box) {
            handle.post([this, weak, current, box] {
                if (const auto self = weak.lock(); self && !closed && current == id)
                    onBox(box);
            });
        });
        try {
            attempt.pc = std::make_shared<rtc::PeerConnection>(configuration());
            watchGathering(attempt.pc, [this, current] {
                if (current == id && !finished) {
                    attempt.gathered = true;
                    sendOffer(false);
                }
            });
            attempt.pc->onStateChange([gone = onLoop([this, current] { if (current == id) broken(); })](rtc::PeerConnection::State s) {
                if (s == rtc::PeerConnection::State::Failed || s == rtc::PeerConnection::State::Closed)
                    gone();
            });
            attempt.channel = attempt.pc->createDataChannel(kChannelName); // makes the offer too
            attempt.channel->onOpen(onLoop([this, current] { if (current == id) opened(); }));
        } catch (const std::exception& e) {
            LogWarn("p2p") << "Cannot start a connection: " << e.what() << std::endl;
            return fail("blocked");
        }
        later([this, current] { if (current == id) sendOffer(false); }, kFirstBoxAfter);
        repeatOffer(current);
    }

    void repeatOffer(const std::string& current) {
        later([this, current] {
            if (finished || current != id || answered)
                return;
            if (attempt.described)
                sendOffer(true);
            repeatOffer(current);
        }, std::chrono::milliseconds(2500 + 1000 * std::min(offersSent, 3)));
    }

    void sendOffer(bool again) {
        if (finished || !attempt.pc)
            return;
        const std::string sdp = attempt.currentSdp();
        if (sdp.empty() || (!again && sdp == attempt.sentSdp))
            return;
        attempt.described = true;
        attempt.sentSdp = sdp;
        ++offersSent;
        board->publish(secrets.topic, SealP2pBox(secrets.offerKey, {id, sdp, 0, {}}));
    }

    void onBox(const std::string& box) {
        const auto answer = OpenP2pBox(secrets.answerKey, box);
        // The id is new and random for each attempt, so an old answer can never fit.
        if (finished || !answer || answer->id != id || !attempt.pc)
            return;
        try {
            if (!answered) {
                attempt.setRemote(answer->sdp, rtc::Description::Type::Answer);
                answered = answeredOnce = true;
                deadline = std::max(deadline, Clock::now() + patience() + 1s);
                later([this, current = id] { if (current == id) broken(); }, patience());
            } else {
                attempt.addCandidates(rtc::Description(answer->sdp, rtc::Description::Type::Answer));
            }
        } catch (const std::exception& e) {
            LogDebug("p2p") << "Bad answer: " << e.what() << std::endl;
        }
    }

    void opened() {
        if (finished || !attempt.channel || !attempt.channel->isOpen())
            return;
        finished = true;
        Attempt a = std::move(attempt);
        attempt = Attempt();
        a.release();
        board->close(replyTopic);
        LogInfo("p2p") << "Connected directly" << std::endl;
        if (const auto cb = onOpen)
            cb(std::move(a.pc), std::move(a.channel));
        else
            a.drop();
    }

    void broken() {
        if (finished)
            return;
        if (retried)
            return fail("blocked");
        // Routers sometimes let the second try through, and by now either side may know an
        // outside address it did not know before.
        retried = true;
        deadline = std::max(deadline, Clock::now() + patience() + 4s);
        begin();
    }

    void watchTime() {
        if (finished)
            return;
        if (!boardSeen && board->connected()) {
            // Reaching the meeting servers can take most of the time; the host still needs some.
            boardSeen = true;
            deadline = std::max(deadline, Clock::now() + std::chrono::milliseconds(options.timeoutMs / 2));
        }
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        if (left <= 0ms)
            return fail(answeredOnce ? "blocked" : boardSeen ? "no_host" : "no_board");
        later([this] { watchTime(); }, std::min(left, 500ms));
    }

    void fail(const char* reason) {
        if (finished)
            return;
        finished = true;
        attempt.drop();
        board->close(replyTopic);
        LogInfo("p2p") << "No direct connection: " << reason << std::endl;
        if (const auto cb = onFailed)
            cb(reason);
    }

    void cleanUp() override {
        finished = true;
        if (!replyTopic.empty() && board)
            board->close(replyTopic);
        attempt.drop();
    }
};

P2pGuest::P2pGuest(std::string roomCode, P2pOptions options)
        : m(std::make_shared<Impl>(std::move(roomCode), std::move(options))) {}

P2pGuest::~P2pGuest() {
    m->shutDown();
}

void P2pGuest::onOpen(std::function<void(std::shared_ptr<rtc::PeerConnection>,
                                         std::shared_ptr<rtc::DataChannel>)> cb) {
    m->onOpen = std::move(cb);
}

void P2pGuest::onFailed(std::function<void(std::string)> cb) {
    m->onFailed = std::move(cb);
}

void P2pGuest::start() {
    if (!m->started.exchange(true))
        m->later([impl = m.get()] { impl->run(); });
}
