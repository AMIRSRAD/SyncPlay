#pragma once
// A small web server on loopback with the bad habits of real ones.
#include <QFile>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#include <atomic>

class BadServer : public QThread {
public:
    explicit BadServer(const QString& dir) : m_dir(dir) {
        start();
        while (!port) msleep(1);
    }
    ~BadServer() override { quit(); wait(); }
    QString url(const QString& file) const { return QStringLiteral("http://127.0.0.1:%1/%2").arg(port.load()).arg(file); }

    std::atomic<int> port{0}, requests{0};
    std::atomic<int> status{200};
    std::atomic<bool> silent{false};     // accept, but never answer
    std::atomic<qint64> limit{-1};       // nothing beyond this byte of the file...
    std::atomic<bool> hold{false};       // ...and then: keep the line open in silence, or hang up
    std::atomic<bool> ranges{true};

protected:
    void run() override {
        QTcpServer server;
        server.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (QTcpSocket* s = server.nextPendingConnection()) {
                QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                QObject::connect(s, &QTcpSocket::readyRead, s, [this, s] {
                    if (!s->peek(65536).contains("\r\n\r\n")) return;
                    answer(s, s->readAll());
                });
            }
        });
        port = server.serverPort();
        exec();
    }

private:
    void answer(QTcpSocket* s, const QByteArray& request) {
        ++requests;
        if (silent) return;
        const QList<QByteArray> first = request.left(request.indexOf("\r\n")).split(' ');
        if (status != 200) {
            s->write("HTTP/1.1 " + QByteArray::number(status) + " No\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            s->disconnectFromHost();
            return;
        }
        QFile f(m_dir + QString::fromUtf8(first.value(1)));
        if (!f.open(QIODevice::ReadOnly)) {
            s->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            s->disconnectFromHost();
            return;
        }
        qint64 from = 0;
        if (const qsizetype r = request.toLower().indexOf("range: bytes="); r >= 0 && ranges)
            from = request.mid(r + 13, 20).split('-').value(0).toLongLong();
        const qint64 size = f.size();
        QByteArray head = from > 0 ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + QByteArray::number(from) + '-' +
                                         QByteArray::number(size - 1) + '/' + QByteArray::number(size) + "\r\n"
                                   : QByteArray("HTTP/1.1 200 OK\r\n");
        if (ranges) head += "Accept-Ranges: bytes\r\n";
        s->write(head + "Content-Type: video/x-matroska\r\nConnection: close\r\nContent-Length: " + QByteArray::number(size - from) + "\r\n\r\n");
        f.seek(from);
        const qint64 end = from > limit + 4096 ? -1 : limit.load(); // the index at the end of the file stays readable
        s->write(end >= 0 ? f.read(std::max<qint64>(0, end - from)) : f.readAll());
        if (end >= 0 && hold) return;
        s->disconnectFromHost();
    }
    QString m_dir;
};
