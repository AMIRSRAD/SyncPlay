#pragma once

#include <QString>
#include <functional>

// yt-dlp plays web pages for us and stops working when those pages change, so it can be renewed
// without waiting for a new SyncPlay. Both functions block: worker threads only.
namespace YtDlp {

// "2026.12.12" from the program's file information; empty when there is none.
QString versionOf(const QString& exe);

struct Result {
    QString version; // now in use
    bool same = false; // it was the newest already, nothing was downloaded
    QString error;   // a sentence; the old one is still there
};

// Fetches yt-dlp.exe and its checksum list from `source` (a release's download address), checks
// it, starts it once with --version and only then puts it into `folder` as yt-dlp.exe.
// `current` is the program in use now, or empty.
Result update(const QString& source, const QString& folder, const QString& current,
              const std::function<void(double)>& progress);

inline constexpr const char* kSource = "https://github.com/yt-dlp/yt-dlp/releases/latest/download";

} // namespace YtDlp
