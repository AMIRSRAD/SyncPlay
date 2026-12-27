#include "SingleInstance.h"

#include <QDir>
#include <QFileInfo>
#include <windows.h>

namespace SingleInstance {
namespace {
constexpr ULONG_PTR kArgument = 0x53504C31; // 'SPL1', shared with 1.x
constexpr UINT_PTR kFlush = 1;
constexpr const wchar_t* kTitle = L"SyncPlay 2"; // tells our stand-in window from a real 1.x one

std::function<void(const QStringList&)> g_receive;
QStringList g_waiting;
HWND g_window = nullptr, g_oldStyle = nullptr;

// Tests use their own names, so they never meet a real player.
std::wstring suffix() { return qEnvironmentVariable("SYNCPLAY_INSTANCE").toStdWString(); }
std::wstring mutexName() { return L"Local\\SyncPlay_SingleInstance" + suffix(); }
std::wstring v1Class() { return L"SyncPlay" + suffix(); }
std::wstring v2Class() { return L"SyncPlay2.Receiver" + suffix(); }

LRESULT CALLBACK receiverProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COPYDATA) {
        const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (!data || data->dwData != kArgument || !data->lpData || data->cbData < sizeof(wchar_t) || data->cbData > 128 * 1024)
            return FALSE;
        const auto* text = static_cast<const wchar_t*>(data->lpData);
        const size_t length = wcsnlen(text, data->cbData / sizeof(wchar_t));
        if (length && g_waiting.size() < 2000)
            g_waiting << QString::fromWCharArray(text, qsizetype(length));
        // Explorer starts one process per selected file; collect them for a moment.
        SetTimer(g_window, kFlush, 120, nullptr);
        return TRUE;
    }
    if (msg == WM_TIMER && wp == kFlush) {
        KillTimer(h, kFlush);
        if (const QStringList args = std::exchange(g_waiting, {}); g_receive && !args.isEmpty())
            g_receive(args);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

HWND makeReceiver(const std::wstring& name) {
    WNDCLASSW c{};
    c.lpfnWndProc = receiverProc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = name.c_str();
    RegisterClassW(&c);
    // Top level but never shown: FindWindow does not see message-only windows.
    const HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, name.c_str(), kTitle, WS_POPUP, 0, 0, 0, 0,
                                   nullptr, nullptr, c.hInstance, nullptr);
    // Behind everything: FindWindow then prefers a real 1.x window, and the oldest of ours.
    SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    return h;
}

HWND findV1() {
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, v1Class().c_str(), nullptr))) {
        wchar_t title[32]{};
        InternalGetWindowText(h, title, 32); // never waits for the other process
        if (wcscmp(title, kTitle) != 0)
            return h;
    }
    return nullptr;
}

bool send(HWND target, const QStringList& args) {
    DWORD process = 0;
    GetWindowThreadProcessId(target, &process);
    AllowSetForegroundWindow(process);
    bool sent = false;
    for (const QString& arg : args) {
        const std::wstring text = arg.toStdWString();
        COPYDATASTRUCT data{kArgument, DWORD((text.size() + 1) * sizeof(wchar_t)), const_cast<wchar_t*>(text.c_str())};
        DWORD_PTR result = 0;
        if (SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 5000, &result) && result)
            sent = true;
    }
    return sent;
}
} // namespace

QStringList absolute(const QStringList& args) {
    QStringList out;
    for (const QString& a : args) {
        if (a.isEmpty() || a.startsWith(QLatin1String("--")))
            continue;
        out << (a.contains(QLatin1String("://")) ? a : QDir::toNativeSeparators(QDir::cleanPath(QDir::current().absoluteFilePath(a))));
    }
    return out;
}

bool handOver(const QStringList& args) {
    // Held until the process ends; the installer looks for it too.
    CreateMutexW(nullptr, FALSE, mutexName().c_str());
    if (GetLastError() != ERROR_ALREADY_EXISTS || args.isEmpty())
        return false;
    // The other copy may be starting at this very moment (many files selected in Explorer).
    for (int i = 0; i < 40; ++i) {
        if (const HWND ours = FindWindowW(v2Class().c_str(), nullptr))
            return send(ours, args);
        if (const HWND old = findV1(); old && IsWindowVisible(old)) {
            if (!send(old, args))
                return false;
            if (IsIconic(old))
                ShowWindow(old, SW_RESTORE);
            SetForegroundWindow(old);
            return true;
        }
        Sleep(50);
    }
    return false;
}

void listen(std::function<void(const QStringList&)> receive) {
    g_receive = std::move(receive);
    if (g_window)
        return;
    // With several windows open the oldest gets the calls; when it closes, the next one does.
    g_window = makeReceiver(v2Class());
    if (!findV1()) // a running 1.x keeps receiving its own
        g_oldStyle = makeReceiver(v1Class());
}

void stopListening() {
    g_receive = nullptr;
    for (HWND* h : {&g_window, &g_oldStyle})
        if (*h)
            DestroyWindow(std::exchange(*h, nullptr));
}

} // namespace SingleInstance
