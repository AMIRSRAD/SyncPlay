#pragma once

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>

// Small web requests on worker threads (WinHTTP). Uses the app's proxy setting; local
// addresses stay direct. Certificates are always checked and https never falls back to http.
namespace Http {

using Cancel = std::shared_ptr<std::atomic<bool>>;

struct Request {
    QString url;
    QByteArray body; // not empty: POST, JSON
    QList<QPair<QString, QString>> headers;
    QString agent = QStringLiteral("SyncPlay");
    qint64 maxBytes = 16 << 20;
    // Called with each piece instead of collecting it in Reply::body. False stops.
    std::function<bool(const char* data, qint64 size, qint64 total)> sink;
    Cancel cancel;
};

struct Reply {
    int status = 0;    // 0: no answer (offline, blocked, timed out)
    QByteArray body;
    bool complete = false; // everything the server promised arrived
};

Reply get(const Request& r); // blocks: worker threads only

// `done` runs on the GUI thread, unless `cancel` was set meanwhile.
void start(Request r, std::function<void(Reply)> done);

} // namespace Http
