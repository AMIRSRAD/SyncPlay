#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QSize>
#include <QString>

#include <memory>

class QQmlEngine;

// Pictures under the seek bar, from a second mpv that is small, silent and lazy: its own graphics
// device, key frames only, low priority. It starts with the first request and ends after a while
// without any, so films watched without touching the bar pay nothing.
class SeekPreview : public QObject {
    Q_OBJECT
public:
    explicit SeekPreview(const QString& shaderCache);
    ~SeekPreview() override;
    void open(const QString& path, double duration, QSize shape, bool stream, const QString& proxy);
    void close(); // lets go of the file at once
    bool isOpen() const { return !m_path.isEmpty(); }
    void request(double time);
    bool alive() const; // tests: is the second mpv running?

signals:
    void ready(double time, const QString& source);

private:
    struct Worker;
    std::shared_ptr<Worker> m_worker;
    QString m_path, m_shaderCache;
    double m_duration = 0, m_step = 1;
    quint64 m_film = 0;
    bool m_slow = false; // this stream answers too slowly to be of use
};

void addPreviewProvider(QQmlEngine* engine);
