#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// Small rules of the player that need neither mpv nor a window.
namespace PlayerUtil {

bool isUrl(const QString& path);           // has a scheme and is not a plain file path
bool isRemoteFile(const QString& path);    // a file on the host's PC (openRemoteFile)
QString remoteUrl(const QString& id, const QString& name);
QString remoteId(const QString& url);
bool isAllowedUrl(const QString& url);     // schemes a stream may use
// ffmpeg can open it as it is; anything else is a web page and needs yt-dlp.
bool isDirectMedia(const QString& url);
QString urlHost(const QString& url);

bool isVideoFile(const QString& name);
// Video files of a folder in Explorer's order, full native paths.
QStringList videosInFolder(const QString& dir);

QString cleanTitle(const QString& pathOrUrl);
QString languageName(const QString& code);
QString codecName(const QString& codec);
QString channelName(int channels);
// track: one entry of mpv's track-list. number: position among its kind, from 1.
QString trackLabel(const QVariantMap& track, int number);
QString resolutionName(int width, int height);
QString fpsName(double fps);

QString findYtDlp(bool everywhere); // everywhere: also in PATH, which may name slow drives; off the GUI thread
QString ytdlFormat(const QString& quality, int screenHeight);

// Why a file or stream did not open, as a sentence with the next step.
struct Failure {
    QString message;
    bool permanent = false; // trying again cannot help
};
Failure explainFailure(const QString& path, bool stream, const QString& mpvError, const QStringList& log);

// The 1.x rule: colourful pixels count more, grey pictures give no colour,
// and the result is held in a range that is readable as an accent.
QColor livelyColor(const QImage& picture);

// Drift correction plays at 0.97..1.03 of the chosen speed. People should see the chosen one.
double shownSpeed(double speed, bool guest);

} // namespace PlayerUtil
