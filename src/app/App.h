#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QQuickWindow>
#include <QUrl>
#include <QVariantList>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>
#include <memory>

// App-wide services for the UI: window, dialogs, links, toasts, updates.
//
// The window from QML
//   Window {                      // plain Window: no `flags`, no x/y, no `visibility`
//       Item { id: bar            // the strip that moves the window
//           Button { id: min; onClicked: win.showMinimized() }
//           Button { id: max; onClicked: App.toggleMaximised() }
//           Button { id: close; onClicked: win.close() } }
//       Component.onCompleted: { App.setTitleBar(bar); App.setCaptionButtons(min, max, close) }
//   }
// - The native frame is removed but stays real: shadow, round corners, edges, snap, Alt+Space.
// - Anything in the bar that takes the mouse (buttons, MouseArea, TapHandler, text fields) keeps
//   working by itself; the rest of the bar drags, double-click maximises, right-click opens the
//   window menu. Items drawn above the bar (popups, dialogs) win over it.
// - The caption buttons are ordinary buttons: hovered, pressed and onClicked work. Windows also
//   shows its snap layouts over `max`.
// - App.maximised tells which icon to draw. Fullscreen only through App.fullscreen.
// - Position, size and maximised state are kept and restored; `width`/`height` in QML are the
//   first-run size. The window appears after its first frame, so nothing flashes.
class App : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool testMode READ testMode CONSTANT)
    Q_PROPERTY(bool fullscreen READ fullscreen WRITE setFullscreen NOTIFY fullscreenChanged)
    // Newer release found ("2.1.0"), or empty.
    Q_PROPERTY(QString updateVersion READ updateVersion NOTIFY updateChanged)
    Q_PROPERTY(bool updateBusy READ updateBusy NOTIFY updateChanged)
    Q_PROPERTY(double updateProgress READ updateProgress NOTIFY updateChanged)
    // SyncPlay appears in Explorer's "Open with" list.
    Q_PROPERTY(bool openWithRegistered READ openWithRegistered NOTIFY openWithChanged)
    Q_PROPERTY(bool maximised READ maximised NOTIFY maximisedChanged)
    // yt-dlp, the helper that plays web pages. "idle" | "busy" | "done" (renewed) | "newest"
    // (it was already) | "error" (a toast says why; the old one stays).
    Q_PROPERTY(QString ytDlpState READ ytDlpState NOTIFY ytDlpChanged)
    Q_PROPERTY(bool ytDlpBusy READ ytDlpBusy NOTIFY ytDlpChanged)
    Q_PROPERTY(QString ytDlpVersion READ ytDlpVersion NOTIFY ytDlpChanged) // "2026.12.12", or empty
    Q_PROPERTY(double ytDlpProgress READ ytDlpProgress NOTIFY ytDlpChanged) // 0..1 while busy

public:
    static App* instance();
    static App* create(QQmlEngine*, QJSEngine*);

    QString version() const;
    bool testMode() const;
    bool fullscreen() const;
    void setFullscreen(bool on);
    QString updateVersion() const;
    bool updateBusy() const;
    double updateProgress() const;
    bool openWithRegistered() const;
    QString ytDlpState() const;
    bool ytDlpBusy() const { return ytDlpState() == QLatin1String("busy"); }
    QString ytDlpVersion() const; // the first call looks it up; ytDlpChanged follows
    double ytDlpProgress() const;

    // Called once from main() when the window exists. Sets up the frameless window
    // (snap layouts, shadow, rounded corners, resize borders), taskbar and media keys.
    void attachWindow(QQuickWindow* window);
    QQuickWindow* window() const { return m_window; }

    // See the top of this file. Safe to call again with other items; null removes them.
    Q_INVOKABLE void setTitleBar(QQuickItem* bar) { m_titleBar = bar; }
    Q_INVOKABLE void setCaptionButtons(QQuickItem* min, QQuickItem* max, QQuickItem* close) {
        m_minButton = min; m_maxButton = max; m_closeButton = close;
    }
    Q_INVOKABLE void toggleMaximised() {
        if (m_window && !fullscreen())
            maximised() ? m_window->showNormal() : m_window->showMaximized();
    }
    bool maximised() const { return m_window && m_window->windowStates().testFlag(Qt::WindowMaximized); }
    QQuickItem* titleBar() const { return m_titleBar; }
    QQuickItem* minButton() const { return m_minButton; }
    QQuickItem* maxButton() const { return m_maxButton; }
    QQuickItem* closeButton() const { return m_closeButton; }

    // Command line, a second launch, drag and drop, or a syncplay:// link.
    // Media opens directly (queued when a film is already open); links raise inviteReceived
    // and never join by themselves. Arguments starting with "--" are always ignored.
    Q_INVOKABLE void openArguments(const QStringList& args);

    // Native pickers. Results arrive through the signals' callbacks: they never block QML.
    Q_INVOKABLE void pickMedia(bool addToPlaylist = false);
    Q_INVOKABLE void pickSubtitle();
    Q_INVOKABLE void pickAudio(); // another sound track for the film
    Q_INVOKABLE void pickChatFile();
    Q_INVOKABLE void pickShader();
    Q_INVOKABLE void pickScreenshotFolder();
    // Files dropped on the window. Subtitles load as subtitles, media opens, several media
    // files make a playlist; toChat sends them to the chat instead.
    Q_INVOKABLE void dropped(const QList<QUrl>& urls, bool toChat);

    Q_INVOKABLE void copyText(const QString& text);
    Q_INVOKABLE QString clipboardText() const;
    // True and sends the picture to the chat if the clipboard holds one.
    Q_INVOKABLE bool pasteImageToChat();
    // http/https only; anything else is ignored.
    Q_INVOKABLE void openLink(const QString& url);
    Q_INVOKABLE void showInFolder(const QString& path);
    Q_INVOKABLE void openPath(const QString& path); // safe file types only

    Q_INVOKABLE void setOpenWithRegistered(bool on);
    Q_INVOKABLE void checkForUpdates();
    // Downloads the installer, checks it, and runs it after asking (UI side).
    Q_INVOKABLE void installUpdate();
    // Fetches the newest yt-dlp, only when the user asks for it.
    Q_INVOKABLE void updateYtDlp();
    Q_INVOKABLE void openLogFolder();

    // Taskbar flash + optional sound when the window is not active.
    Q_INVOKABLE void notifyMessage(const QString& sender, const QString& text);

    // kind: "info" | "good" | "warn" | "bad". The UI shows toasts; C++ code calls this.
    Q_INVOKABLE void toast(const QString& text, const QString& kind = QStringLiteral("info"));

    static QString formatTime(double seconds);          // 1:23:45 / 4:05
    Q_INVOKABLE QString time(double seconds) const { return formatTime(seconds); }
    Q_INVOKABLE QString fileSize(double bytes) const;

signals:
    void toastRequested(const QString& text, const QString& kind);
    void fullscreenChanged();
    void updateChanged();
    void ytDlpChanged();
    void openWithChanged();
    void maximisedChanged();
    // The user clicked an invite. The UI must ask before joining (untrusted input).
    // willLeave: accepting ends the current room.
    void inviteReceived(const QString& code, const QString& where, const QString& link, bool willLeave);

private:
    explicit App(QObject* parent = nullptr);
    QPointer<QQuickWindow> m_window;
    QPointer<QQuickItem> m_titleBar, m_minButton, m_maxButton, m_closeButton;
    struct Private;
    std::unique_ptr<Private> d;

public:
    ~App() override;
};
