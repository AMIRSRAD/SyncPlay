#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../src/session/RemoteFile.h"

// Guest side of "watch the host's file": turns reads into range requests (see range_server.h),
// keeps what came in, reads ahead, and carries on after a reconnect.
class RemoteSource : public std::enable_shared_from_this<RemoteSource> {
public:
    static std::shared_ptr<RemoteSource> create(); // also makes it known to openRemoteFile()
    ~RemoteSource();

    // What the host offers now; an empty id = nothing. Files opened from another id end.
    void setOffer(const std::string& id, int64_t size);
    // The connection to the host, or null while it is down: reads then wait.
    void setSender(std::function<bool(std::vector<uint8_t>)> send);
    void onData(const std::vector<uint8_t>& frame); // any thread
    void close();                                   // the room is gone for good

    std::shared_ptr<RemoteFile> open(const std::string& id);

    struct Stats {
        double bytesPerSecond = 0.0;
        int64_t cached = 0;
        int inFlight = 0;
    };
    Stats stats() const;

private:
    RemoteSource();
    struct Shared;
    class File;
    std::shared_ptr<Shared> m;
};
