#pragma once

#include <QString>
#include <QStringList>
#include <optional>

// Reading links and file names that come from outside. No side effects.
namespace Links {

struct Invite {
    QString code;
    QString where; // for people: "192.168.1.5:49152", or "" when the code alone finds the room
    QString link;  // as received, for Session::join
};

// syncplay://join?code=…&url=… (any order, trailing slash allowed). Empty when it is not a valid
// invite: a link gives a stranger control over playback, so one bad part rejects all of it.
std::optional<Invite> parseInvite(const QString& text);

// Something the player can open over the network.
bool isStreamUrl(const QString& text);
// http or https with a host, nothing else. Safe to hand to the browser.
bool isWebLink(const QString& text);
// Without "user:password@": for storing and showing.
QString withoutSecrets(const QString& url);

bool isMedia(const QString& path);
bool isSubtitle(const QString& path);
bool isImage(const QString& path);
// Types that cannot run code when opened with their default app.
bool isSafeToOpen(const QString& path);

// Media files of a folder and its subfolders (two levels), in the order people expect:
// "Episode 2" before "Episode 10". Reads the disk: not on the GUI thread.
QStringList mediaIn(const QString& folder);
void sortNaturally(QStringList& paths);

} // namespace Links
