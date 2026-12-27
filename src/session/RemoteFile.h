#pragma once

#include <cstdint>
#include <memory>
#include <string>

// Reading a file that another peer has, a piece at a time. mpv's stream thread calls read();
// the session core answers from its cache or asks the host. All calls are thread-safe.
class RemoteFile {
public:
    virtual ~RemoteFile() = default;
    virtual int64_t size() const = 0;
    // Blocks until at least one byte is there. Returns bytes read, 0 at the end, -1 when
    // cancelled or the host is gone for good. Short network drops wait instead of failing.
    virtual int64_t read(int64_t offset, char* buffer, uint64_t bytes) = 0;
    virtual void cancel() = 0; // wakes read(); used on seek-away, close and shutdown
};

// Null when the room, the host or that file is gone.
std::shared_ptr<RemoteFile> openRemoteFile(const std::string& id);
