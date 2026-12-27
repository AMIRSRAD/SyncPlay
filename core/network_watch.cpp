#include "network_watch.h"

#include "test_mode.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

struct NetworkWatch::Impl {
    HANDLE handle = nullptr;
    std::function<void()> changed;

    static void WINAPI onChange(void* context, MIB_IPINTERFACE_ROW*, MIB_NOTIFICATION_TYPE) {
        static_cast<Impl*>(context)->changed();
    }
};

NetworkWatch::NetworkWatch() = default;
NetworkWatch::~NetworkWatch() { stop(); }

void NetworkWatch::start(std::function<void()> changed) {
    if (m || TestMode())
        return;
    m = std::make_unique<Impl>();
    m->changed = std::move(changed);
    if (NotifyIpInterfaceChange(AF_UNSPEC, Impl::onChange, m.get(), FALSE, &m->handle) != NO_ERROR)
        m.reset();
}

void NetworkWatch::stop() {
    if (m)
        CancelMibChangeNotify2(m->handle); // waits for a running call
    m.reset();
}
#else
struct NetworkWatch::Impl {};
NetworkWatch::NetworkWatch() = default;
NetworkWatch::~NetworkWatch() = default;
void NetworkWatch::start(std::function<void()>) {}
void NetworkWatch::stop() {}
#endif
