#include "Http.h"

#include <QCoreApplication>
#include <QHostAddress>
#include <QUrl>
#include <thread>
#include <windows.h>
#include <winhttp.h>

#include "core/net_proxy.h"

#pragma comment(lib, "winhttp.lib")

namespace Http {
namespace {
struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET v) : h(v) {}
    ~Handle() { if (h) WinHttpCloseHandle(h); }
    Handle(const Handle&) = delete;
    operator HINTERNET() const { return h; }
};
const wchar_t* w(const std::wstring& s) { return s.c_str(); }
} // namespace

Reply get(const Request& r) {
    Reply out;
    const QUrl url(r.url, QUrl::StrictMode);
    const bool secure = url.scheme() == QLatin1String("https");
    const bool local = QHostAddress(url.host()).isLoopback();
    if (!url.isValid() || url.host().isEmpty() || (!secure && !local)) // plain http only for the tests
        return out;
    QString proxy = QString::fromStdString(GetAppProxy());
    proxy = proxy.mid(proxy.indexOf(QLatin1String("://")) + (proxy.contains(QLatin1String("://")) ? 3 : 1));
    if (local)
        proxy.clear();
    const std::wstring agent = r.agent.toStdWString(), proxyW = proxy.toStdWString();
    const Handle session(WinHttpOpen(w(agent), local ? WINHTTP_ACCESS_TYPE_NO_PROXY
                                               : proxy.isEmpty() ? WINHTTP_ACCESS_TYPE_DEFAULT_PROXY
                                                                 : WINHTTP_ACCESS_TYPE_NAMED_PROXY,
                                     proxy.isEmpty() ? WINHTTP_NO_PROXY_NAME : w(proxyW), WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session)
        return out;
    WinHttpSetTimeouts(session, 8000, 8000, 8000, 15000);
    const std::wstring host = url.host(QUrl::FullyEncoded).toStdWString();
    const Handle connection(WinHttpConnect(session, w(host), INTERNET_PORT(url.port(secure ? 443 : 80)), 0));
    if (!connection)
        return out;
    QString target = url.path(QUrl::FullyEncoded);
    if (target.isEmpty())
        target = '/';
    if (url.hasQuery())
        target += '?' + url.query(QUrl::FullyEncoded);
    const std::wstring targetW = target.toStdWString();
    const bool post = !r.body.isEmpty();
    const Handle request(WinHttpOpenRequest(connection, post ? L"POST" : L"GET", w(targetW), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0));
    if (!request)
        return out;
    QString headers;
    for (const auto& [name, value] : r.headers)
        if (!value.contains('\r') && !value.contains('\n'))
            headers += name + ": " + value + "\r\n";
    if (post)
        headers += "Content-Type: application/json\r\n";
    const std::wstring headersW = headers.toStdWString();
    if (!headersW.empty())
        WinHttpAddRequestHeaders(request, w(headersW), DWORD(-1), WINHTTP_ADDREQ_FLAG_ADD);
    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, post ? const_cast<char*>(r.body.data()) : WINHTTP_NO_REQUEST_DATA,
                            DWORD(r.body.size()), DWORD(r.body.size()), 0) ||
        !WinHttpReceiveResponse(request, nullptr))
        return out;
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
    out.status = int(status);
    wchar_t lengthText[32]{};
    size = sizeof(lengthText);
    qint64 total = -1, received = 0;
    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lengthText, &size,
                            WINHTTP_NO_HEADER_INDEX))
        total = _wtoi64(lengthText);
    std::vector<char> buffer(64 * 1024);
    for (;;) {
        DWORD got = 0;
        if (r.cancel && *r.cancel)
            return out;
        if (!WinHttpReadData(request, buffer.data(), DWORD(buffer.size()), &got))
            return out;
        if (got == 0)
            break;
        received += got;
        if (received > r.maxBytes)
            return out;
        // An error page is never the file that was asked for.
        if (r.sink && out.status == 200) {
            if (!r.sink(buffer.data(), got, total))
                return out;
        } else {
            out.body.append(buffer.data(), got);
        }
    }
    out.complete = total < 0 || received == total;
    return out;
}

void start(Request r, std::function<void(Reply)> done) {
    std::thread([r = std::move(r), done = std::move(done)]() mutable {
        Reply reply = get(r);
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(app, [reply = std::move(reply), done = std::move(done), cancel = r.cancel] {
                if (!cancel || !*cancel)
                    done(reply);
            }, Qt::QueuedConnection);
    }).detach();
}
} // namespace Http
