#pragma once

#include <QElapsedTimer>
#include <QString>
#include <QTimer>
#include <functional>
#include <string>
#include <vector>

#include "core/port_mapping.h"

// The link for a friend with SyncPlay 1.x or the Android app. They need an address, and only the
// router or a web service knows ours, so both are asked when somebody wants the link, never before.
class OldInvite {
public:
    // The room as it is right now. No code = it is over.
    struct Room {
        std::string code, home; // home: "ws://192.168.1.5:49152"
        uint16_t port = 0;
        std::vector<std::string> addresses; // of this PC, the most likely one first
        bool internet = true;               // the user lets friends from other networks in
    };
    struct Result {
        QString link; // empty = there is none
        QString text; // what the friend can do with it
        const char* kind;
    };
    // The world outside this PC. With SYNCPLAY_TEST=1 it is never asked; tests put in their own.
    struct World {
        std::function<void(uint16_t port, const std::vector<std::string>& addresses)> askRouter;
        std::function<PortMappingStatus()> router;
        std::function<void()> lookUp;     // our public address
        std::function<bool()> lookingUp;
        std::function<std::string()> address;
    };
    static World& world();

    OldInvite(std::function<Room()> room, std::function<void()> takesLonger, std::function<void(Result)> done);
    void start(); // again while it runs: no second question
    void stop() { m_timer.stop(); }

    static Result best(const Room& room, const PortMappingStatus& router, const std::string& address);

private:
    void look();
    std::function<Room()> m_room;
    std::function<void()> m_takesLonger;
    std::function<void(Result)> m_done;
    QTimer m_timer;
    QElapsedTimer m_since;
    bool m_told = false;
};
