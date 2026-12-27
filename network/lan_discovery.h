#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Finding rooms on the same network by UDP broadcast. The room code is never sent.
// Anyone on the network can claim to be a room: names and titles are cut to size and freed of
// control characters, but they are still a stranger's words.
// The "app" in every packet: "syncplay". In test mode each process has a name of its own (or the
// one in SYNCPLAY_TEST_NET), so programs tested side by side do not find each other's rooms.
const std::string& LanAppName();

struct LanRoom {
    std::string id;      // random per room: 8 to 32 letters, digits or dashes
    std::string name;    // "Sara's room"
    std::string title;   // film
    int people = 1;
    std::string address; // "ws://192.168.1.5:49152", address taken from the packet itself
};

class LanAnnouncer {
public:
    LanAnnouncer();
    ~LanAnnouncer();     // sends a goodbye
    // loopbackOnly: other programs on this PC, never the network (tests).
    bool start(const LanRoom& room, uint16_t relayPort, bool loopbackOnly);
    void update(const LanRoom& room);
    void stop();
private:
    struct Impl;
    std::shared_ptr<Impl> m;
};

class LanBrowser {
public:
    LanBrowser();
    ~LanBrowser();
    // onChange may come from any thread; then read rooms(). Rooms vanish after 10 s of silence.
    // This PC's own room is in the list too: leave it out by its id. stop() may be called from
    // onChange; from any other thread it waits for a running onChange, so hold no lock it needs.
    bool start(bool loopbackOnly, std::function<void()> onChange);
    void stop();
    std::vector<LanRoom> rooms() const;
private:
    struct Impl;
    std::shared_ptr<Impl> m;
};

// The adapters discovery uses right now: real or virtual networks with a private address where
// a broadcast can reach somebody. Tunnels without broadcast (most VPNs) are left out.
struct LanAdapter {
    std::string name;
    uint32_t address = 0; // host byte order
    uint32_t mask = 0;
    bool operator==(const LanAdapter&) const = default;
};
std::vector<LanAdapter> lanAdapters();
