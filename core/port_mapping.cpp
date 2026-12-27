#include "port_mapping.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>

#include <miniupnpc/miniupnpc.h>
#include <miniupnpc/upnpcommands.h>
#include <miniupnpc/upnperrors.h>

#include "logging.h"
#include "test_mode.h"

namespace {

using State = PortMappingStatus::State;

constexpr const char* kLeaseSeconds = "3600";
constexpr auto kRenewEvery = std::chrono::minutes(20);

std::mutex g_mutex;
std::condition_variable g_cv;
PortMappingStatus g_status;
uint64_t g_generation = 0; // bumped to tell the current worker to clean up
int g_workers = 0;
// Held for a worker's whole life, so a new mapping never races the removal of
// the previous one.
std::mutex g_routerMutex;

struct Gateway {
    UPNPUrls urls{};
    IGDdatas data{};
    char lanAddress[64]{};
    bool valid = false;

    Gateway() = default;
    Gateway(const Gateway&) = delete;
    Gateway& operator=(const Gateway&) = delete;
    ~Gateway() { reset(); }

    void reset() {
        if (valid)
            FreeUPNPUrls(&urls);
        valid = false;
    }
};

bool FindGatewayOn(const char* lanAddress, Gateway& gw) {
    if (TestMode()) {
        // Tests must never touch the real router: talk to a stand-in instead.
        const std::string url = EnvValue(L"SYNCPLAY_TEST_ROUTER");
        gw.valid = !url.empty() && UPNP_GetIGDFromUrl(url.c_str(), &gw.urls, &gw.data, gw.lanAddress,
                                             sizeof(gw.lanAddress)) == 1;
        return gw.valid;
    }
    int error = 0;
    UPNPDev* devices = upnpDiscover(1500, lanAddress, nullptr, UPNP_LOCAL_PORT_ANY, 0, 2, &error);
    if (!devices)
        return false;
#if MINIUPNPC_API_VERSION >= 18
    char wan[64]{};
    const int result = UPNP_GetValidIGD(devices, &gw.urls, &gw.data, gw.lanAddress,
                                        sizeof(gw.lanAddress), wan, sizeof(wan));
    const bool usable = result == 1 || result == 2; // 2: connected, private WAN address
#else
    const int result = UPNP_GetValidIGD(devices, &gw.urls, &gw.data, gw.lanAddress,
                                        sizeof(gw.lanAddress));
    const bool usable = result == 1;
#endif
    freeUPNPDevlist(devices);
    if (result != 0 && !usable)
        FreeUPNPUrls(&gw.urls);
    gw.valid = usable;
    return usable;
}

int AddMapping(const Gateway& gw, uint16_t external, uint16_t internal) {
    const std::string ext = std::to_string(external);
    const std::string in = std::to_string(internal);
    const auto add = [&](const char* lease) {
        return UPNP_AddPortMapping(gw.urls.controlURL, gw.data.first.servicetype, ext.c_str(),
                                   in.c_str(), gw.lanAddress, "SyncPlay", "TCP", nullptr, lease);
    };
    int result = add(kLeaseSeconds);
    // Many routers only accept permanent mappings; we remove ours when done.
    if (result != UPNPCOMMAND_SUCCESS && result != 718)
        result = add("0");
    return result;
}

void RemoveMapping(const Gateway& gw, uint16_t external) {
    UPNP_DeletePortMapping(gw.urls.controlURL, gw.data.first.servicetype,
                           std::to_string(external).c_str(), "TCP", nullptr);
}

PortMappingStatus OpenPort(uint16_t port, const std::vector<std::string>& lanAddresses,
                           Gateway& gw) {
    PortMappingStatus status;
    status.state = State::Failed;
    status.internalPort = port;
    for (const auto& address : lanAddresses) {
        if (FindGatewayOn(address.c_str(), gw))
            break;
    }
    if (!gw.valid) {
        LogInfo("upnp") << "No UPnP router found" << std::endl;
        return status;
    }

    status.routerFound = true;
    char external[64]{};
    if (UPNP_GetExternalIPAddress(gw.urls.controlURL, gw.data.first.servicetype, external) ==
            UPNPCOMMAND_SUCCESS &&
        external[0] != '\0') {
        if (!IsPublicIPv4(external)) {
            LogInfo("upnp") << "Router has no public address of its own" << std::endl;
            status.state = State::SharedAddress;
            return status;
        }
        status.externalIp = external;
    }

    // 718: that outside port already belongs to another device; try the next.
    for (int i = 0; i < 5 && port + i <= 65535; ++i) {
        const uint16_t candidate = static_cast<uint16_t>(port + i);
        const int result = AddMapping(gw, candidate, port);
        if (result == UPNPCOMMAND_SUCCESS) {
            status.externalPort = candidate;
            status.state = State::Mapped;
            LogInfo("upnp") << "Router forwards port " << candidate << " to " << port << std::endl;
            break;
        }
        const char* text = strupnperror(result);
        LogWarn("upnp") << "Port mapping refused: " << result << " " << (text ? text : "")
                        << std::endl;
        if (result != 718)
            break;
    }
    return status;
}

void Worker(uint64_t generation, uint16_t port, std::vector<std::string> lanAddresses) {
    {
        std::lock_guard<std::mutex> router(g_routerMutex);
        WSADATA wsa{};
        const bool winsock = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
        Gateway gw;
        uint16_t mapped = 0;
        bool worked = false;
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (generation != g_generation)
                    break;
            }
            // Renewing the lease is just adding the same mapping again. If that
            // fails (router restarted, network changed) start over.
            if (!mapped || AddMapping(gw, mapped, port) != UPNPCOMMAND_SUCCESS) {
                gw.reset();
                const PortMappingStatus status = OpenPort(port, lanAddresses, gw);
                mapped = status.externalPort;
                std::lock_guard<std::mutex> lock(g_mutex);
                if (generation == g_generation)
                    g_status = status;
            }
            std::unique_lock<std::mutex> lock(g_mutex);
            if (!mapped && !worked)
                break; // the user can retry by copying the link again
            if (!mapped) { // it worked before: the router may be starting again
                if (g_cv.wait_for(lock, std::chrono::minutes(1), [&] { return generation != g_generation; }))
                    break;
                continue;
            }
            worked = true;
            if (g_cv.wait_for(lock, kRenewEvery, [&] { return generation != g_generation; }))
                break;
        }
        if (mapped)
            RemoveMapping(gw, mapped);
        gw.reset();
        if (winsock)
            WSACleanup();
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    --g_workers;
    g_cv.notify_all();
}

} // namespace

bool IsPublicIPv4(const std::string& address) {
    in_addr parsed{};
    if (inet_pton(AF_INET, address.c_str(), &parsed) != 1)
        return false;
    const uint32_t ip = ntohl(parsed.s_addr);
    const uint32_t a = ip >> 24;
    const uint32_t b = (ip >> 16) & 0xFF;
    return !(a == 0 || a == 10 || a == 127 || a >= 224 || (a == 100 && b >= 64 && b <= 127) ||
             (a == 169 && b == 254) || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168));
}

void RequestPortMapping(uint16_t port, const std::vector<std::string>& lanAddresses) {
    if (port == 0)
        return;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_status.internalPort == port &&
        (g_status.state == State::Working || g_status.state == State::Mapped))
        return;
    g_status = {};
    g_status.state = State::Working;
    g_status.internalPort = port;
    ++g_workers;
    std::thread(Worker, ++g_generation, port, lanAddresses).detach();
    g_cv.notify_all();
}

void ReleasePortMapping(int waitMs) {
    std::unique_lock<std::mutex> lock(g_mutex);
    ++g_generation;
    g_status = {};
    g_cv.notify_all();
    if (waitMs > 0)
        g_cv.wait_for(lock, std::chrono::milliseconds(waitMs), [] { return g_workers == 0; });
}

PortMappingStatus GetPortMappingStatus() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_status;
}
