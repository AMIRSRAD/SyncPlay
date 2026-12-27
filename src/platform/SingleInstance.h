#pragma once

#include <QString>
#include <QStringList>
#include <functional>

// One running player that receives the files and links of later launches.
//
// 1.x uses the mutex Local\SyncPlay_SingleInstance, a window of class "SyncPlay" and WM_COPYDATA
// ('SPL1', one message per argument). 2.x holds the same mutex and answers on the same class, so
// a file opened through an old shortcut arrives here; and hands its own arguments to a 1.x that is
// already running. It never touches a running 1.x in any other way.
namespace SingleInstance {

// Before Qt starts. True: another window took the arguments, this process can end.
// Without arguments a second window opens, as in 1.x (handy for trying a room alone).
bool handOver(const QStringList& args);

// This process is the one to call from now on. `receive` runs on this thread with the arguments
// of one launch; several launches at once (many files selected in Explorer) arrive together.
void listen(std::function<void(const QStringList&)> receive);
void stopListening();

// Relative file names become full paths: the running copy has another working folder.
QStringList absolute(const QStringList& args);

} // namespace SingleInstance
