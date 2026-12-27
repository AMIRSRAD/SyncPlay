#pragma once

#include <windows.h>
#include <winhttp.h>

#include <deque>
#include <functional>
#include <memory>
#include <string>

#include "worker_loop.h"

// WebSocket client on WinHTTP. rtc::WebSocket cannot be used for wss on Windows: libdatachannel
// (0.24) skips certificate checks there and only logs it. WinHTTP checks chain, name and dates
// against the Windows root store, and goes through HTTP proxies.
//
// Lives on one WorkerLoop: create, send, close and all events happen on its thread.
class WssClient : public std::enable_shared_from_this<WssClient> {
public:
    struct Events {
        std::function<void()> opened;
        std::function<void(const std::string& data)> message; // text or binary, whole
        // Once, unless close() came first. Reason: "tls", "timeout", "http <code>", "error <n>".
        std::function<void(const std::string& reason)> closed;
    };
    // proxy: "" or "http://host:port". Always returns a client; failures arrive as closed().
    static std::shared_ptr<WssClient> open(const std::string& url, const std::string& subprotocol,
                                           const std::string& proxy, WorkerLoop::Handle loop,
                                           Events events);
    ~WssClient();

    void send(std::string data, bool text);
    // No events after this. Must be called before letting go of the client.
    void close();

private:
    struct Context;
    WssClient(WorkerLoop::Handle loop, Events events)
            : m_loop(std::move(loop)), m_events(std::move(events)) {}
    static void CALLBACK onStatus(HINTERNET handle, DWORD_PTR context, DWORD status, LPVOID info,
                                  DWORD size);
    void connect(const std::string& url, const std::string& subprotocol, const std::string& proxy);
    void handle(DWORD status, DWORD value, WINHTTP_WEB_SOCKET_STATUS read);
    void upgrade();
    void receive();
    void sendNext();
    void fail(const std::string& reason);
    void later(void (WssClient::*what)(const std::string&), const std::string& argument, int ms);
    void onConnectTimeout(const std::string&);

    WorkerLoop::Handle m_loop;
    Events m_events;
    HINTERNET m_session = nullptr;
    HINTERNET m_connection = nullptr;
    HINTERNET m_request = nullptr;
    HINTERNET m_socket = nullptr;
    bool m_done = false;
    bool m_badCertificate = false;
    // WinHTTP reads and writes these until the handle is closed; its Context keeps us alive.
    std::string m_sending;
    bool m_sendingText = false;
    bool m_sendBusy = false;
    std::deque<std::pair<std::string, bool>> m_queue;
    std::string m_incoming;
    char m_buffer[16 * 1024];
};
