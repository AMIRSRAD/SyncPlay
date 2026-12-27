#pragma once

#include <QString>
#include <QVariantList>

// OpenSubtitles without network and player.
namespace SubtitleRules {
// Their file fingerprint: size plus the sums of the first and last 64 KiB. Reads the disk.
QString fingerprint(const QString& path);
QString query(const QString& fingerprint, const QString& words, const QString& languages);
// [{id, language, name, downloads, exact}], exact matches first, then the most downloaded.
QVariantList results(const QByteArray& json, bool* ok);
QString safeName(const QString& suggested, const QString& id);
} // namespace SubtitleRules
