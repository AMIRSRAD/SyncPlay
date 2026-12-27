#include "RemoteStream.h"

#include <QString>

#include <atomic>
#include <mutex>
#include <set>

#include <mpv/client.h>
#include <mpv/stream_cb.h>

#include "PlayerLog.h"
#include "PlayerUtil.h"
#include "RemoteFile.h"

namespace {

struct Stream {
    std::shared_ptr<RemoteFile> file;
    int64_t position = 0;
    std::atomic<bool> cancelled{false};
};
std::mutex g_lock;
std::set<Stream*> g_open;

int64_t readFn(void* p, char* buffer, uint64_t bytes) {
    auto* s = static_cast<Stream*>(p);
    if (s->cancelled) return -1;
    const int64_t n = s->file->read(s->position, buffer, bytes);
    if (n > 0) s->position += n;
    return s->cancelled ? -1 : n;
}

int64_t seekFn(void* p, int64_t offset) {
    auto* s = static_cast<Stream*>(p);
    if (offset < 0 || offset > s->file->size()) return MPV_ERROR_GENERIC;
    return s->position = offset;
}

int64_t sizeFn(void* p) { return static_cast<Stream*>(p)->file->size(); }

void cancelFn(void* p) {
    auto* s = static_cast<Stream*>(p);
    s->cancelled = true;
    s->file->cancel();
}

void closeFn(void* p) {
    auto* s = static_cast<Stream*>(p);
    {
        std::lock_guard lock(g_lock);
        g_open.erase(s);
    }
    s->file->cancel();
    delete s;
}

int openFn(void*, char* uri, mpv_stream_cb_info* info) {
    const QString id = PlayerUtil::remoteId(QString::fromUtf8(uri));
    auto file = openRemoteFile(id.toStdString());
    if (!file) return MPV_ERROR_LOADING_FAILED;
    auto* s = new Stream{std::move(file)};
    {
        std::lock_guard lock(g_lock);
        g_open.insert(s);
    }
    info->cookie = s;
    info->read_fn = readFn;
    info->seek_fn = seekFn;
    info->size_fn = sizeFn;
    info->close_fn = closeFn;
    info->cancel_fn = cancelFn;
    return 0;
}

} // namespace

void registerRemoteStream(mpv_handle* mpv) { mpv_stream_cb_add_ro(mpv, "syncplay-remote", nullptr, openFn); }

void cancelRemoteStreams() {
    std::lock_guard lock(g_lock);
    for (Stream* s : g_open) cancelFn(s);
}
