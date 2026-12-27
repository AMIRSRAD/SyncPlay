#pragma once

#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>

// Pictures in the chat. Slow and careful, so everything here is called on a worker thread.
// Only PNG, JPEG, WebP and GIF, recognised by content (never by name), and the size is checked
// before anything is decoded. Still pictures are always written again as our own file: that
// removes hidden extras such as where a photo was taken, and nothing a friend sent is shown as is.
namespace ChatPictures {

constexpr qint64 kMaxFile = 8 * 1024 * 1024; // larger ones travel as ordinary files
constexpr int kLongSide = 2048;

struct Result {
    QString path;        // our copy; empty when it is not a usable picture
    QSize size;
    qint64 bytes = 0;
};

QByteArray formatOf(const QByteArray& head);  // "png" "jpeg" "webp" "gif" or ""
Result take(const QString& file, const QString& folder);
Result save(const QImage& image, const QString& folder, const QString& prefix);
// Our file names carry the size, so the row has the right shape before the picture arrives.
// It is only a hint: anything unlikely gives an invalid size.
QSize sizeHint(const QString& fileName);
void prune(const QString& folder, qint64 maxBytes); // oldest first

} // namespace ChatPictures
