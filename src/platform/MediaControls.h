#pragma once

#include <QByteArray>
#include <QString>
#include <functional>
#include <memory>
#include <windows.h>

// The Windows media flyout, lock screen and media keys (System Media Transport Controls).
class MediaControls {
public:
    enum class Command { Play, Pause, Next, Previous, Stop };
    struct State {
        bool media = false, playing = false, hasNext = false, hasPrevious = false, video = true;
        QString title, subtitle;
        double position = 0, duration = 0, speed = 1;
    };

    // Both run on the GUI thread.
    std::function<void(Command)> onCommand;
    std::function<void(double)> onSeek;

    MediaControls();
    ~MediaControls();
    bool attach(HWND window); // false when this Windows has none
    void update(const State& s); // cheap when nothing changed; position jumps are noticed
    void setPicture(const QByteArray& jpeg); // empty = none

private:
    struct Private;
    std::shared_ptr<Private> d;
};
