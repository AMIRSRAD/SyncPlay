#include "wss_client.h"

#include "../core/utf.h"

namespace {
constexpr size_t kMaxMessage = 256 * 1024;
constexpr size_t kMaxQueued = 256;
constexpr int kConnectTimeoutMs = 15000;
} // namespace

// Given to WinHTTP with each handle and freed with the handle's last callback.
struct WssClient::Context {
    std::shared_ptr<WssClient> client;
};

std::shared_ptr<WssClient> WssClient::open(const std::string& url, const std::string& subprotocol,
                                           const std::string& proxy, WorkerLoop::Handle loop,
                                           Events events) {
    std::shared_ptr<WssClient> client(new WssClient(std::move(loop), std::move(events)));
    client->connect(url, subprotocol, proxy);
    client->later(&WssClient::onConnectTimeout, {}, kConnectTimeoutMs);
    return client;
}

WssClient::~WssClient() = default;

void WssClient::later(void (WssClient::*what)(const std::string&), const std::string& argument, int ms) {
    m_loop.post([weak = weak_from_this(), what, argument] {
        if (const auto self = weak.lock(); self && !self->m_done)
            ((*self).*what)(argument);
    }, std::chrono::milliseconds(ms));
}

void WssClient::onConnectTimeout(const std::string&) {
    if (!m_socket)
        fail("timeout");
}

void WssClient::connect(const std::string& url, const std::string& subprotocol,
                        const std::string& proxy) {
    const auto giveUp = [&] { later(&WssClient::fail, "error " + std::to_string(GetLastError()), 0); };
    // WinHTTP only knows the http names of the schemes.
    const bool secure = url.rfind("wss://", 0) == 0;
    if (!secure && url.rfind("ws://", 0) != 0) {
        SetLastError(ERROR_WINHTTP_INVALID_URL);
        return giveUp();
    }
    const std::wstring address = WideFromUtf8("http" + url.substr(2));
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts))
        return giveUp();
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring path = parts.dwUrlPathLength ? parts.lpszUrlPath : L"/";

    std::string proxyHost = proxy;
    if (const size_t scheme = proxyHost.find("://"); scheme != std::string::npos)
        proxyHost.erase(0, scheme + 3);
    while (!proxyHost.empty() && proxyHost.back() == '/')
        proxyHost.pop_back();
    const std::wstring proxyName = WideFromUtf8(proxyHost);
    m_session = proxyName.empty()
                    ? WinHttpOpen(L"SyncPlay/2", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC)
                    : WinHttpOpen(L"SyncPlay/2", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxyName.c_str(),
                                  WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
    if (!m_session)
        return giveUp();
    WinHttpSetTimeouts(m_session, kConnectTimeoutMs, kConnectTimeoutMs, kConnectTimeoutMs,
                       kConnectTimeoutMs);
    WinHttpSetStatusCallback(m_session, &WssClient::onStatus,
                             WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_SECURE_FAILURE |
                                 WINHTTP_CALLBACK_FLAG_HANDLES,
                             0);
    m_connection = WinHttpConnect(m_session, host.c_str(), parts.nPort, 0);
    if (!m_connection)
        return giveUp();
    m_request = WinHttpOpenRequest(m_connection, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!m_request)
        return giveUp();
    // From here on WinHTTP always reports HANDLE_CLOSING with this context, which frees it.
    auto* context = new Context{shared_from_this()};
    DWORD_PTR value = reinterpret_cast<DWORD_PTR>(context);
    if (!WinHttpSetOption(m_request, WINHTTP_OPTION_CONTEXT_VALUE, &value, sizeof(value))) {
        giveUp();
        delete context;
        return;
    }
    // The handshake must come from the server we asked, without cookies or sign-ins.
    DWORD off = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    WinHttpSetOption(m_request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
    if (!WinHttpSetOption(m_request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0))
        return giveUp();
    if (!subprotocol.empty())
        WinHttpAddRequestHeaders(m_request, WideFromUtf8("Sec-WebSocket-Protocol: " + subprotocol).c_str(),
                                 static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD);
    if (!WinHttpSendRequest(m_request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, value))
        giveUp();
}

void CALLBACK WssClient::onStatus(HINTERNET, DWORD_PTR contextValue, DWORD status, LPVOID info,
                                  DWORD size) {
    auto* context = reinterpret_cast<Context*>(contextValue);
    if (!context)
        return;
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        delete context;
        return;
    }
    DWORD value = 0;
    WINHTTP_WEB_SOCKET_STATUS read{};
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        value = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        if (size >= sizeof(read))
            read = *static_cast<WINHTTP_WEB_SOCKET_STATUS*>(info);
        break;
    case WINHTTP_CALLBACK_STATUS_SECURE_FAILURE:
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
    case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE:
        break;
    default:
        return;
    }
    context->client->m_loop.post([weak = context->client->weak_from_this(), status, value, read] {
        if (const auto self = weak.lock(); self && !self->m_done)
            self->handle(status, value, read);
    });
}

void WssClient::handle(DWORD status, DWORD value, WINHTTP_WEB_SOCKET_STATUS read) {
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_SECURE_FAILURE:
        m_badCertificate = true;
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        fail(m_badCertificate || value == ERROR_WINHTTP_SECURE_FAILURE ? "tls"
             : value == ERROR_WINHTTP_TIMEOUT                          ? "timeout"
                                                                       : "error " + std::to_string(value));
        break;
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        if (!WinHttpReceiveResponse(m_request, nullptr))
            fail("error " + std::to_string(GetLastError()));
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        upgrade();
        break;
    case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE:
        m_sendBusy = false;
        sendNext();
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: {
        if (read.eBufferType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE)
            return fail("closed by server");
        m_incoming.append(m_buffer, read.dwBytesTransferred);
        if (m_incoming.size() > kMaxMessage)
            return fail("message too large");
        if (read.eBufferType == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE ||
            read.eBufferType == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
            const std::string message = std::exchange(m_incoming, {});
            if (m_events.message)
                m_events.message(message);
        }
        if (!m_done)
            receive();
        break;
    }
    }
}

void WssClient::upgrade() {
    DWORD code = 0, size = sizeof(code);
    WinHttpQueryHeaders(m_request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
    if (code != HTTP_STATUS_SWITCH_PROTOCOLS)
        return fail("http " + std::to_string(code));
    auto* context = new Context{shared_from_this()};
    m_socket = WinHttpWebSocketCompleteUpgrade(m_request, reinterpret_cast<DWORD_PTR>(context));
    if (!m_socket) {
        const DWORD error = GetLastError();
        delete context;
        return fail("error " + std::to_string(error));
    }
    WinHttpCloseHandle(std::exchange(m_request, nullptr));
    // Quiet for hours is normal; the protocols above notice a dead server with their own pings.
    DWORD forever = 0;
    WinHttpSetOption(m_socket, WINHTTP_OPTION_RECEIVE_TIMEOUT, &forever, sizeof(forever));
    receive();
    if (!m_done && m_events.opened)
        m_events.opened();
}

void WssClient::receive() {
    const DWORD error = WinHttpWebSocketReceive(m_socket, m_buffer, sizeof(m_buffer), nullptr, nullptr);
    if (error != NO_ERROR)
        fail("error " + std::to_string(error));
}

void WssClient::send(std::string data, bool text) {
    if (m_done)
        return;
    if (m_queue.size() >= kMaxQueued)
        return fail("server does not read");
    m_queue.emplace_back(std::move(data), text);
    sendNext();
}

void WssClient::sendNext() {
    if (m_sendBusy || m_queue.empty() || !m_socket || m_done)
        return;
    std::tie(m_sending, m_sendingText) = std::move(m_queue.front());
    m_queue.pop_front();
    m_sendBusy = true;
    const DWORD error = WinHttpWebSocketSend(
        m_socket,
        m_sendingText ? WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE
                      : WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE,
        m_sending.data(), static_cast<DWORD>(m_sending.size()));
    if (error != NO_ERROR)
        fail("error " + std::to_string(error));
}

void WssClient::fail(const std::string& reason) {
    if (m_done)
        return;
    const auto self = shared_from_this(); // the owner may let go of us in closed()
    const auto closed = std::move(m_events.closed);
    close();
    if (closed)
        closed(reason);
}

void WssClient::close() {
    m_done = true;
    for (HINTERNET* handle : {&m_socket, &m_request, &m_connection, &m_session})
        if (*handle)
            WinHttpCloseHandle(std::exchange(*handle, nullptr));
}
