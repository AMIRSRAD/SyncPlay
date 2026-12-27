#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

// A public notice board two peers use to find each other. It carries small opaque boxes on a
// random-looking topic and learns nothing about the room (docs/v2/SESSION-CORE.md, "Meeting").
//
// Boxes may be lost, repeated, late or forged, and a sender may hear its own: whoever reads them
// must check. Boxes are printable ASCII; topics are 20 letters or digits (longer ones are cut
// by trackers). Callbacks come one at a time per board. Destroying a board waits for a running
// callback, unless it is done from that callback.
class Rendezvous {
public:
    using OnBox = std::function<void(const std::string& box)>; // any thread
    virtual ~Rendezvous() = default;                            // unsubscribes, never calls back after
    virtual void open(const std::string& topic, OnBox onBox) = 0;
    virtual void publish(const std::string& topic, const std::string& box) = 0;
    virtual bool connected() const = 0;
    // Connects now instead of at the first open() or publish().
    virtual void start() {}
    // Stops listening to one topic.
    virtual void close(const std::string& topic) { (void)topic; }
    // One line per server, for the log and the live probe. No topics, no addresses of people.
    virtual std::vector<std::string> status() const { return {}; }
};

struct MeetingServer {
    enum class Kind { Mqtt, Tracker };
    Kind kind;
    std::string url; // ws:// or wss://
};
// The one place that names the public servers.
std::vector<MeetingServer> defaultMeetingServers();

// Several independent servers behind one interface: publishes to all, removes duplicates.
// With SYNCPLAY_TEST=1 this is the local board: tests never reach the internet.
std::shared_ptr<Rendezvous> makePublicRendezvous();
std::shared_ptr<Rendezvous> makePublicRendezvous(std::vector<MeetingServer> servers);
// In-process board for tests. Every board made here is a door to the same one.
std::shared_ptr<Rendezvous> makeLocalRendezvous();
