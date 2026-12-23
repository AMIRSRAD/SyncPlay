#pragma once

#include <exception>
#include <memory>
#include <string>

#include <rtc/websocket.hpp>

#include "../core/logging.h"

// WebSocket::send() throws if the peer has just gone away, and checking isOpen()
// first is not enough: the socket closes on the network thread at any moment.
// Always send through this; an uncaught throw ends the whole app.
inline bool SafeSend(const std::shared_ptr<rtc::WebSocket>& socket, const std::string& payload) {
    if (!socket || !socket->isOpen())
        return false;
    try {
        socket->send(payload);
        return true;
    } catch (const std::exception& e) {
        LogWarn("signaling") << "Send failed: " << e.what() << std::endl;
        return false;
    }
}
