#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Asks the router (UPnP IGD) to forward the hosting port to this PC, so internet
// invite links work without manual router setup.
//
// Only for rooms open to the internet: a LAN-only session must not expose a port. The
// mapping is leased, renewed while the session lasts, and removed when it ends.
struct PortMappingStatus {
    enum class State {
        Idle,
        Working,
        Mapped,        // the router accepted the mapping
        Failed,        // no UPnP router, or it refused
        SharedAddress, // the router itself has no public address (CGNAT / double NAT)
    };
    State state = State::Idle;
    uint16_t internalPort = 0;
    uint16_t externalPort = 0;
    std::string externalIp; // the router's own WAN address; only set when public
    bool routerFound = false; // it speaks UPnP, even if it refused
};

// lanAddresses: this PC's IPv4 addresses, most likely one first. Discovery is a
// multicast and must leave through the adapter the router is on, which is often
// not Windows' default one when VPN or virtual adapters are present.
// Does nothing if the port is already mapped or being worked on.
void RequestPortMapping(uint16_t port, const std::vector<std::string>& lanAddresses);

// Remove our mapping. With waitMs > 0, blocks up to that long for it to finish
// (used at exit; otherwise the lease expires on its own).
void ReleasePortMapping(int waitMs = 0);

PortMappingStatus GetPortMappingStatus();

// False for private, CGNAT (100.64/10), loopback, link-local and invalid input.
bool IsPublicIPv4(const std::string& address);
