#pragma once
#include <QStringList>
// Every call the UI makes into the demo backend, so the click test can see that a button does something.
inline QStringList& calls() { static QStringList l; return l; }
inline void called(const char* what) { calls() << what; }
