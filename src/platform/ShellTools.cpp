#include "ShellTools.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <atomic>
#include <cmath>
#include <functional>
#include <mmsystem.h>
#include <shellapi.h>
#include <shlobj.h>
#include <thread>

#pragma comment(lib, "winmm.lib")

namespace ShellTools {
namespace {
const QString kClasses = QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\");
const char* kExtensions[] = {".mp4", ".mkv", ".mov", ".avi", ".webm", ".m4v", ".ts", ".m2ts", ".wmv", ".flv", ".mpg", ".mpeg"};

void inBackground(std::function<void()> work) {
    std::thread([work = std::move(work)] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        work();
        if (SUCCEEDED(com))
            CoUninitialize();
    }).detach();
}

QString exePath() {
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
    return QString::fromWCharArray(path);
}

QString command() { return QStringLiteral("\"%1\" \"%2\"").arg(exePath(), QStringLiteral("%1")); }

QString read(const QString& key, const QString& name = QStringLiteral(".")) {
    return QSettings(kClasses + key, QSettings::NativeFormat).value(name).toString();
}
void write(const QString& key, const QString& name, const QString& value) {
    QSettings(kClasses + key, QSettings::NativeFormat).setValue(name, value);
}
void removeKey(const QString& key) {
    const std::wstring path = L"Software\\Classes\\" + QDir::toNativeSeparators(key).toStdWString();
    RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
}

// The program a "…\shell\open\command" value starts.
QString programOf(const QString& command) {
    if (command.startsWith('"'))
        return command.mid(1, command.indexOf('"', 1) - 1);
    return command.section(' ', 0, 0);
}

void tellExplorer() {
    // Waits for other programs, so not on the GUI thread: it once froze start-up.
    std::thread([] { SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr); }).detach();
}
} // namespace

void openUrl(const QString& url) {
    inBackground([u = url.toStdWString()] { ShellExecuteW(nullptr, L"open", u.c_str(), nullptr, nullptr, SW_SHOWNORMAL); });
}

void openFile(const QString& path) {
    inBackground([p = QDir::toNativeSeparators(path).toStdWString()] {
        ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    });
}

void showInFolder(const QString& path) {
    inBackground([path] {
        const bool file = QFileInfo(path).isFile();
        const QString target = file || QFileInfo(path).isDir() ? path : QFileInfo(path).absolutePath();
        PIDLIST_ABSOLUTE id = nullptr;
        if (FAILED(SHParseDisplayName(QDir::toNativeSeparators(target).toStdWString().c_str(), nullptr, &id, 0, nullptr)))
            return;
        if (file)
            SHOpenFolderAndSelectItems(id, 0, nullptr, 0);
        else {
            SHELLEXECUTEINFOW e{sizeof(e)};
            e.fMask = SEE_MASK_IDLIST;
            e.lpIDList = id;
            e.lpVerb = L"open";
            e.nShow = SW_SHOWNORMAL;
            ShellExecuteExW(&e);
        }
        CoTaskMemFree(id);
    });
}

bool openWithRegistered() { return !read("SyncPlay.Video/shell/open/command").isEmpty(); }

bool ownedByAnotherCopy() {
    for (const char* key : {"SyncPlay.Video/shell/open/command", "syncplay/shell/open/command"}) {
        const QString program = programOf(read(key));
        if (!program.isEmpty() && QFileInfo(program) != QFileInfo(exePath()) && QFileInfo::exists(program))
            return true;
    }
    return false;
}

void registerOpenWith(bool on) {
    const QString app = QStringLiteral("Applications/SyncPlay.exe");
    if (on) {
        write("SyncPlay.Video", ".", "SyncPlay Video");
        write("SyncPlay.Video/DefaultIcon", ".", '"' + exePath() + "\",0");
        write("SyncPlay.Video/shell/open/command", ".", command());
        write(app, "FriendlyAppName", "SyncPlay");
        write(app, "ApplicationDescription", "SyncPlay media player");
        write(app + "/shell/open/command", ".", command());
        for (const char* ext : kExtensions) {
            write(QString(ext) + "/OpenWithProgids", "SyncPlay.Video", "");
            write(app + "/SupportedTypes", ext, "");
        }
    } else {
        for (const char* ext : kExtensions)
            QSettings(kClasses + ext + "\\OpenWithProgids", QSettings::NativeFormat).remove("SyncPlay.Video");
        removeKey("SyncPlay.Video");
        removeKey(app);
    }
    tellExplorer();
}

void registerLinks() {
    if (read("syncplay/shell/open/command") == command())
        return;
    write("syncplay", ".", "URL:SyncPlay Session Link");
    write("syncplay", "URL Protocol", "");
    write("syncplay/shell/open/command", ".", command());
}

void flashTaskbar(HWND window) {
    FLASHWINFO f{sizeof(f), window, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0};
    FlashWindowEx(&f);
}

QByteArray messageSound() {
    constexpr int rate = 44100, samples = rate * 34 / 100;
    QByteArray wav(44 + samples * 2, Qt::Uninitialized);
    const auto put = [&](int at, auto v) { memcpy(wav.data() + at, &v, sizeof(v)); };
    memcpy(wav.data(), "RIFF", 4);
    put(4, uint32_t(36 + samples * 2));
    memcpy(wav.data() + 8, "WAVEfmt ", 8);
    put(16, uint32_t(16)); put(20, uint16_t(1)); put(22, uint16_t(1)); put(24, uint32_t(rate));
    put(28, uint32_t(rate * 2)); put(32, uint16_t(2)); put(34, uint16_t(16));
    memcpy(wav.data() + 36, "data", 4);
    put(40, uint32_t(samples * 2));
    const auto note = [](double t, double hz) { // soft start, quick fade
        if (t < 0)
            return 0.0;
        return std::min(1.0, t / .006) * std::exp(-t * 16) *
               (std::sin(2 * 3.14159265358979 * hz * t) + .25 * std::sin(4 * 3.14159265358979 * hz * t));
    };
    for (int i = 0; i < samples; ++i) {
        const double t = double(i) / rate, end = std::min(1.0, (samples - i) / 600.0);
        put(44 + i * 2, int16_t(std::lround((note(t, 659.3) + note(t - .09, 987.8)) * end * 32767 * .16)));
    }
    return wav;
}

void playMessageSound() {
    static std::atomic<ULONGLONG> last{0};
    const ULONGLONG now = GetTickCount64();
    if (now - last.exchange(now) < 1500)
        return;
    // The first sound opens the audio device, which can take a while.
    std::thread([] {
        static const QByteArray wav = messageSound();
        PlaySoundW(reinterpret_cast<LPCWSTR>(wav.constData()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    }).detach();
}

} // namespace ShellTools
