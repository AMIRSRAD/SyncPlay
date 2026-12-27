#include "ChatPictures.h"

#include <QBuffer>
#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QRandomGenerator>
#include <QRegularExpression>

namespace {
constexpr int kMaxSide = 16000;
constexpr qint64 kMaxPixels = 50'000'000;

bool plausible(QSize s) {
    return s.width() > 0 && s.height() > 0 && s.width() <= kMaxSide && s.height() <= kMaxSide &&
           qint64(s.width()) * s.height() <= kMaxPixels;
}

QString nameFor(const QString& folder, const QString& prefix, QSize size, const char* extension) {
    QDir().mkpath(folder);
    return QStringLiteral("%1/%2-%3x%4-%5.%6").arg(folder, prefix).arg(size.width()).arg(size.height())
            .arg(QRandomGenerator::system()->generate64(), 16, 16, QLatin1Char('0')).arg(QLatin1StringView(extension));
}
} // namespace

QByteArray ChatPictures::formatOf(const QByteArray& head) {
    if (head.startsWith("\x89PNG\r\n\x1a\n")) return "png";
    if (head.startsWith("\xff\xd8\xff")) return "jpeg";
    if (head.startsWith("GIF87a") || head.startsWith("GIF89a")) return "gif";
    if (head.size() >= 12 && head.startsWith("RIFF") && head.mid(8, 4) == "WEBP") return "webp";
    return {};
}

ChatPictures::Result ChatPictures::take(const QString& file, const QString& folder) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly) || f.size() <= 0 || f.size() > kMaxFile)
        return {};
    QByteArray data = f.read(kMaxFile);
    f.close();
    const QByteArray format = formatOf(data);
    if (format.isEmpty())
        return {};
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    // This decoder and no other, whatever the content might also look like.
    QImageReader reader(&buffer, format);
    reader.setAutoDetectImageFormat(false);
    const QSize size = reader.size();
    if (!plausible(size))
        return {};
    if (format == "gif") {
        // Moving pictures keep their frames, if showing them all fits in reasonable memory.
        const int frames = reader.imageCount();
        if (frames > 1 && size.width() <= 1280 && size.height() <= 1280 &&
            qint64(size.width()) * size.height() * frames <= 100'000'000 && !reader.read().isNull()) {
            const QString path = nameFor(folder, QStringLiteral("picture"), size, "gif");
            QFile out(path);
            if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size())
                return {};
            return {path, size, data.size()};
        }
        buffer.seek(0);
        reader.setDevice(&buffer);
        reader.setFormat(format);
    }
    reader.setAutoTransform(true); // photos lying on their side
    if (qMax(size.width(), size.height()) > kLongSide)
        reader.setScaledSize(size.scaled(kLongSide, kLongSide, Qt::KeepAspectRatio).expandedTo({1, 1}));
    return save(reader.read(), folder, QStringLiteral("picture"));
}

ChatPictures::Result ChatPictures::save(const QImage& source, const QString& folder, const QString& prefix) {
    if (source.isNull())
        return {};
    QImage image = source;
    if (qMax(image.width(), image.height()) > kLongSide)
        image = image.scaled(kLongSide, kLongSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (image.colorSpace().isValid() && image.colorSpace() != QColorSpace(QColorSpace::SRgb))
        image.convertToColorSpace(QColorSpace(QColorSpace::SRgb));
    image = image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    const auto encode = [&](const char* format, int quality) {
        QByteArray out;
        QBuffer buffer(&out);
        buffer.open(QIODevice::WriteOnly);
        QImageWriter writer(&buffer, format);
        writer.setQuality(quality);
        // Only the pixels: text entries, places and dates stay behind.
        if (!writer.write(QImage(image.constBits(), image.width(), image.height(), image.bytesPerLine(), image.format())))
            out.clear();
        return out;
    };
    // Drawings and screenshots of text stay sharp as PNG; photos and film frames are JPEG.
    QByteArray data;
    const char* extension = "png";
    const bool film = prefix == u"moment";
    if (!film)
        data = encode("png", -1);
    if (film || (!image.hasAlphaChannel() && data.size() > 700 * 1024)) {
        data = encode("jpeg", 88);
        extension = "jpg";
    }
    if (data.isEmpty() || data.size() > kMaxFile)
        return {};
    const QString path = nameFor(folder, prefix, image.size(), extension);
    QFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size())
        return {};
    return {path, image.size(), data.size()};
}

QSize ChatPictures::sizeHint(const QString& fileName) {
    static const QRegularExpression pattern(QStringLiteral("-(\\d{1,5})x(\\d{1,5})-[0-9a-f]{16}\\.(?:png|jpg|gif)$"));
    const auto m = pattern.match(fileName);
    const QSize s(m.captured(1).toInt(), m.captured(2).toInt());
    return m.hasMatch() && s.width() > 0 && s.height() > 0 && s.width() <= kLongSide && s.height() <= kLongSide ? s : QSize();
}

void ChatPictures::prune(const QString& folder, qint64 maxBytes) {
    qint64 total = 0;
    for (const auto& f : QDir(folder).entryInfoList(QDir::Files, QDir::Time)) { // newest first
        total += f.size();
        if (total > maxBytes)
            QFile::remove(f.filePath());
    }
}
