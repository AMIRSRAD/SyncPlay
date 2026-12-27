#include "PublicAddress.h"

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include <windows.h>
#include <winhttp.h>

#include "core/logging.h"
#include "core/net_proxy.h"
#include "core/utf.h"

namespace {

std::mutex g_mutex;
std::string g_address;
std::atomic<bool> g_running{false};

// Plain-text IP echo services, tried in order. Each returns the caller's
// public address as bare text, so no JSON parsing is needed.
struct Endpoint {
    const wchar_t* host;
    const wchar_t* path;
};
const Endpoint kEndpoints[] = {
    {L"api4.ipify.org", L"/"}, // IPv4 first: port forwarding advice only applies to v4
    {L"api.ipify.org", L"/"},
    {L"icanhazip.com", L"/"},
    {L"ifconfig.me", L"/ip"},
};

std::string HttpGetText(const wchar_t* host, const wchar_t* path) {
    std::string body;
    std::string appProxy = GetAppProxy();
    const size_t schemePos = appProxy.find("://");
    if (schemePos != std::string::npos)
        appProxy = appProxy.substr(schemePos + 3);
    const std::wstring proxyW = WideFromUtf8(appProxy);
    HINTERNET session = appProxy.empty()
                            ? WinHttpOpen(L"SyncPlay", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                          WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)
                            : WinHttpOpen(L"SyncPlay", WINHTTP_ACCESS_TYPE_NAMED_PROXY,
                                          proxyW.c_str(), WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session)
        return body;
    WinHttpSetTimeouts(session, 4000, 4000, 4000, 6000);
    if (HINTERNET connect = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0)) {
        if (HINTERNET request = WinHttpOpenRequest(connect, L"GET", path, nullptr,
                                                   WINHTTP_NO_REFERER,
                                                   WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                   WINHTTP_FLAG_SECURE)) {
            WinHttpAddRequestHeaders(request, L"User-Agent: SyncPlay",
                                     static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD);
            if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(request, nullptr)) {
                DWORD status = 0;
                DWORD statusSize = sizeof(status);
                WinHttpQueryHeaders(request,
                                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                                    WINHTTP_NO_HEADER_INDEX);
                if (status == 200) {
                    for (;;) {
                        DWORD avail = 0;
                        if (!WinHttpQueryDataAvailable(request, &avail) || avail == 0)
                            break;
                        if (body.size() + avail > 256) // an IP is tiny; ignore anything else
                            break;
                        std::vector<char> chunk(avail);
                        DWORD read = 0;
                        if (!WinHttpReadData(request, chunk.data(), avail, &read) || read == 0)
                            break;
                        body.append(chunk.data(), read);
                    }
                }
            }
            WinHttpCloseHandle(request);
        }
        WinHttpCloseHandle(connect);
    }
    WinHttpCloseHandle(session);
    return body;
}

// Accept only a bare IPv4/IPv6 literal, never any other text
// that came back, because it goes into an invite link.
bool LooksLikeIpLiteral(const std::string& s) {
    if (s.empty() || s.size() > 45)
        return false;
    bool hasDigit = false;
    for (char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                        (c >= 'A' && c <= 'F') || c == '.' || c == ':';
        if (!ok)
            return false;
        if (c >= '0' && c <= '9')
            hasDigit = true;
    }
    return hasDigit && (s.find('.') != std::string::npos || s.find(':') != std::string::npos);
}

std::string Trimmed(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t'))
        ++start;
    return s.substr(start);
}

} // namespace

void PublicAddress::lookUp() {
    if (g_running.exchange(true))
        return;
    {
        // Never an old answer: a VPN or another network makes it a dead link.
        std::lock_guard lock(g_mutex);
        g_address.clear();
    }
    std::thread([] {
        std::string found;
        for (const auto& ep : kEndpoints) {
            found = Trimmed(HttpGetText(ep.host, ep.path));
            if (LooksLikeIpLiteral(found))
                break;
            found.clear();
        }
        {
            std::lock_guard lock(g_mutex);
            g_address = found;
        }
        g_running = false;
        LogInfo("net") << (found.empty() ? "Public address not found" : "Public address found") << std::endl; // never which
    }).detach();
}

bool PublicAddress::lookingUp() { return g_running; }

std::string PublicAddress::found() {
    std::lock_guard lock(g_mutex);
    return g_address;
}
