#include "Secrets.h"

#include <windows.h>
#include <dpapi.h>

#pragma comment(lib, "crypt32.lib")

namespace Secrets {
static const QLatin1String kMark("dpapi:");

QString protect(const QString& plain) {
    if (plain.isEmpty())
        return {};
    QByteArray bytes = plain.toUtf8();
    DATA_BLOB in{DWORD(bytes.size()), reinterpret_cast<BYTE*>(bytes.data())}, out{};
    if (!CryptProtectData(&in, L"SyncPlay", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    const QString text = kMark + QString::fromLatin1(QByteArray(reinterpret_cast<char*>(out.pbData), int(out.cbData)).toBase64());
    LocalFree(out.pbData);
    return text;
}

QString unprotect(const QString& stored) {
    if (!stored.startsWith(kMark))
        return {};
    QByteArray bytes = QByteArray::fromBase64(stored.mid(kMark.size()).toLatin1());
    DATA_BLOB in{DWORD(bytes.size()), reinterpret_cast<BYTE*>(bytes.data())}, out{};
    if (bytes.isEmpty() || !CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
        return {};
    const QString text = QString::fromUtf8(reinterpret_cast<char*>(out.pbData), int(out.cbData));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return text;
}
} // namespace Secrets
