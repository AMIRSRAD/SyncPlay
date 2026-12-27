#pragma once

#include <QString>

// Text only this Windows user can read back (DPAPI). Used for keys and passwords in settings.json.
namespace Secrets {
QString protect(const QString& plain);  // "" stays ""; "" also when Windows refuses
QString unprotect(const QString& stored); // "" when it belongs to another user or PC
} // namespace Secrets
