#pragma once

#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <functional>
#include <windows.h>

// The normal Windows open dialog on its own thread, so film, chat and sync keep running.
namespace FileDialogs {

struct Request {
    QString title;
    QList<QPair<QString, QString>> filters; // {"Videos", "*.mp4;*.mkv"}
    bool many = false;
    bool folder = false;
    GUID remember{}; // Windows keeps the last folder per id
    QString startIn; // used until there is a remembered folder
    bool alwaysStartThere = false;
};

// `done` runs on the GUI thread with the chosen paths; not at all when cancelled.
// Only one dialog at a time: a second call brings nothing up.
void open(HWND owner, const Request& r, std::function<void(QStringList)> done);

} // namespace FileDialogs
