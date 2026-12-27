#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "link.h"

// Host side of "watch the host's file": answers range requests with pieces of the one file the
// host is playing, and of nothing else. Reads on a thread of its own, takes turns between
// guests, and never queues more than a moment's worth for any of them.
//
// Request, guest -> host ('R', numbers big endian):
//   'R' | request no (4) | offset (8) | length (4) | stream id (16 characters)
//   length 0 withdraws everything that guest asked for before.
// Answer, host -> that guest ('D'):
//   'D' | request no (4) | flags (1) | offset (8) | data
//   flags: 1 = last piece of this request, 2 = there is no such stream (any more)
class RangeServer {
public:
    RangeServer();
    ~RangeServer(); // does not wait for the disk

    // The only file that can be read. An empty id closes it.
    void setFile(const std::string& id, const std::string& utf8Path, int64_t size);
    // Any thread. Malformed requests are ignored.
    void onRequest(const std::shared_ptr<Link>& link, const std::vector<uint8_t>& frame);
    void onDrained();
    void forget(const std::shared_ptr<Link>& link);

    static constexpr uint32_t kMaxLength = 1024 * 1024;

private:
    struct Impl;
    std::shared_ptr<Impl> m;
};
