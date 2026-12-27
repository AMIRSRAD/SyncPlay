// STUB: replaced by the owner of this file.
#include "calls.h"
#include "MpvPlayer.h"

#include <functional>

static bool demo() { return qEnvironmentVariableIntValue("SYNCPLAY_DEMO") % 4 > 1; } // 2 = a film is open
struct MpvPlayer::Private {
};
MpvPlayer::MpvPlayer(QObject* parent) : QObject(parent), d(new Private) {}
MpvPlayer::~MpvPlayer() = default;
MpvPlayer* MpvPlayer::instance() { static auto* s = new MpvPlayer; return s; }
MpvPlayer* MpvPlayer::create(QQmlEngine*, QJSEngine*) { auto* s = instance(); QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership); return s; }
bool MpvPlayer::loadFile(const std::string& path)  { return {}; }
void MpvPlayer::play()  { called(__func__); }
void MpvPlayer::pause()  { called(__func__); }
void MpvPlayer::seek(double time)  { called(__func__); }
void MpvPlayer::setSpeed(double speed)  { called(__func__); }
bool MpvPlayer::isPlaying() const { return {}; }
double MpvPlayer::currentTime() const { return {}; }
double MpvPlayer::duration() const { return {}; }
double MpvPlayer::speed() const { return {}; }
bool MpvPlayer::isSeeking() const { return {}; }
void MpvPlayer::open(const QString& pathOrUrl, double startAt)  { called(__func__); }
void MpvPlayer::openMany(const QStringList& paths, bool append)  { called(__func__); }
void MpvPlayer::closeMedia()  { called(__func__); }
void MpvPlayer::stepFrame(int direction)  { called(__func__); }
void MpvPlayer::next()  { called(__func__); }
void MpvPlayer::previous()  { called(__func__); }
void MpvPlayer::playlistPlay(int index)  { called(__func__); }
void MpvPlayer::playlistRemove(int index)  { called(__func__); }
void MpvPlayer::playlistMove(int from, int to)  { called(__func__); }
void MpvPlayer::playlistShuffle()  { called(__func__); }
void MpvPlayer::addSubtitle(const QString& path)  { called(__func__); }
void MpvPlayer::addExternalAudio(const QString& path)  { called(__func__); }
void MpvPlayer::cycleSubtitle()  { called(__func__); }
void MpvPlayer::cycleAudio()  { called(__func__); }
void MpvPlayer::toggleLoopPoint()  { called(__func__); }
void MpvPlayer::clearLoop()  { called(__func__); }
void MpvPlayer::screenshot(bool withSubtitles)  { called(__func__); }
void MpvPlayer::retry()  { called(__func__); }
void MpvPlayer::requestPreview(double time)  { called(__func__); }
void MpvPlayer::grabFrame(QSize maxSize, std::function<void(QImage)> done)  { called(__func__); }
bool MpvPlayer::hasMedia() const { return demo() && !qEnvironmentVariable("SYNCPLAY_ROOM").contains("nofilm"); }
bool MpvPlayer::loading() const { return {}; }
QString MpvPlayer::path() const { return {}; }
QString MpvPlayer::title() const { return demo() ? QStringLiteral("The Last Lighthouse") : QString(); }
bool MpvPlayer::isStream() const { return {}; }
bool MpvPlayer::isLive() const { return {}; }
bool MpvPlayer::hasVideo() const { return demo(); }
QSize MpvPlayer::videoSize() const { return demo() ? QSize(1440, 900) : QSize(); }
QString MpvPlayer::videoInfo() const { return {}; }
bool MpvPlayer::playingNow() const { return demo(); }
double MpvPlayer::position() const { return demo() ? 3612 : 0; }
double MpvPlayer::mediaDuration() const { return demo() ? 6420 : 0; }
double MpvPlayer::bufferedTo() const { return {}; }
bool MpvPlayer::buffering() const { return {}; }
int MpvPlayer::bufferPercent() const { return {}; }
bool MpvPlayer::recovering() const { return {}; }
bool MpvPlayer::ended() const { return {}; }
double MpvPlayer::playSpeed() const { return 1; }
QVariantList MpvPlayer::audioTracks() const { if (!demo()) return {}; return { QVariantMap{{"id", 1}, {"label", "English, 5.1"}}, QVariantMap{{"id", 2}, {"label", "Commentary"}} }; }
QVariantList MpvPlayer::subtitleTracks() const { if (!demo()) return {}; return { QVariantMap{{"id", 1}, {"label", "English"}}, QVariantMap{{"id", 2}, {"label", QStringLiteral("Persian, forced")}} }; }
int MpvPlayer::audioTrack() const { return demo() ? 1 : 0; }
void MpvPlayer::setAudioTrack(int id)  { called(__func__); }
int MpvPlayer::subtitleTrack() const { return demo() ? 1 : 0; }
void MpvPlayer::setSubtitleTrack(int id)  { called(__func__); }
double MpvPlayer::audioDelay() const { return {}; }
void MpvPlayer::setAudioDelay(double s)  { called(__func__); }
double MpvPlayer::subtitleDelay() const { return {}; }
void MpvPlayer::setSubtitleDelay(double s)  { called(__func__); }
QVariantList MpvPlayer::chapters() const { if (!demo()) return {}; QVariantList l; int i = 0; for (int t : {0, 1210, 2480, 3900, 5230}) l << QVariantMap{{"title", QString("Part %1").arg(++i)}, {"time", t}}; return l; }
QVariantList MpvPlayer::playlist() const { if (!demo()) return {}; QVariantList l; int i = 0; for (auto t : {"The Last Lighthouse", "Night Train North", "Reef, episode 3"}) { l << QVariantMap{{"index", i}, {"title", t}, {"path", t}, {"current", i == 0}}; ++i; } return l; }
int MpvPlayer::playlistIndex() const { return {}; }
bool MpvPlayer::hasNext() const { return demo(); }
bool MpvPlayer::hasPrevious() const { return {}; }
double MpvPlayer::loopStart() const { return -1; }
double MpvPlayer::loopEnd() const { return -1; }
QVariantList MpvPlayer::audioDevices() const { return { QVariantMap{{"name", "auto"}, {"label", "Windows default"}} }; }
QString MpvPlayer::aspect() const { return QStringLiteral("auto"); }
void MpvPlayer::setAspect(const QString& a)  { called(__func__); }
double MpvPlayer::zoom() const { return {}; }
void MpvPlayer::setZoom(double z)  { called(__func__); }
int MpvPlayer::rotation() const { return {}; }
double MpvPlayer::subtitleLift() const { return {}; }
void MpvPlayer::setSubtitleLift(double) {}
void MpvPlayer::setRotation(int degrees)  { called(__func__); }
QColor MpvPlayer::pictureColor() const { return {}; }
bool MpvPlayer::statsOn() const { return {}; }
void MpvPlayer::setStatsOn(bool on)  { called(__func__); }
QVariantList MpvPlayer::stats() const { return {}; }
void MpvPlayer::setDuck(double factor)  { called(__func__); }
void MpvPlayer::openRemoteFile(const QString& id, const QString& name, qint64 size, double startAt)  { called(__func__); }
mpv_handle* MpvPlayer::mpv() const { return {}; }
