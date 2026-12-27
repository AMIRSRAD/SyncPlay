#pragma once

#include <QString>
#include <windows.h>

// Explorer and the registry. Slow shell calls run on worker threads: a busy Explorer or a
// sleeping network drive must never stop the film.
namespace ShellTools {

void openUrl(const QString& url);         // the caller has checked it (Links::isWebLink)
void openFile(const QString& path);       // with its default app; the caller has checked the type
void showInFolder(const QString& path);   // selects the file, or opens the folder

// HKCU, no administrator needed. Never makes SyncPlay the default player.
bool openWithRegistered();
void registerOpenWith(bool on);
void registerLinks(); // syncplay://
// Another working copy owns the entries (for example the installed one, while this is a test build).
bool ownedByAnotherCopy();

void flashTaskbar(HWND window);
// Two soft notes. Skipped when the last one was a moment ago.
void playMessageSound();
QByteArray messageSound(); // WAV, for the tests

} // namespace ShellTools
