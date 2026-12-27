#pragma once

#include <functional>
#include <memory>

// Tells when this PC's network changes: cable, Wi-Fi, VPN, waking up.
class NetworkWatch {
public:
    NetworkWatch();
    ~NetworkWatch();
    // From a system thread, often several times in a row.
    void start(std::function<void()> changed);
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
