#pragma once

#include <QString>
#include <functional>
#include <memory>

#include "Http.h"

// New versions from GitHub releases: look, download, check, run the installer.
// Used by App on the GUI thread; knows nothing about windows or texts.
class Updater {
public:
    struct Release {
        QString version;      // "2.1.0"; empty = nothing newer
        QString installerUrl; // empty when it cannot be installed from here
        QString sha256;       // hex, lower case
        qint64 size = 0;
    };

    // The newest release in GitHub's answer if it is newer than `current`. An installer without a
    // published SHA-256, or from another place than GitHub, is not offered for download.
    static Release parse(const QByteArray& json, const QString& current, bool allowLoopback = false);
    static bool newer(const QString& candidate, const QString& current);

    Updater(QString api, QString folder, QString current);
    ~Updater();

    // `ok` is false when GitHub could not be reached or gave no sensible answer.
    void check(std::function<void(bool ok, const Release&)> done);
    // Downloads and verifies. `file` is empty and `error` a sentence when it failed.
    void download(const Release& r, std::function<void(double)> progress,
                  std::function<void(const QString& file, const QString& error)> done);
    void cancel();

    // Checks the file once more and starts it while nobody can swap it. Blocks while Windows asks
    // for permission. "" when it runs, "cancelled" when the user said no, else a sentence.
    static QString run(const QString& file, const QString& sha256,
                       const std::function<unsigned long(const QString&)>& launch = {});

    static constexpr const char* kApi = "https://api.github.com/repos/AMIRSRAD/SyncPlay/releases/latest";

private:
    QString m_api, m_folder, m_current;
    Http::Cancel m_cancel;
};
