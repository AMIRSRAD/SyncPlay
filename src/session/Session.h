#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QObject>
#include <QVariantList>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>
#include <memory>

class ChatModel;
class PeerModel;
class SyncSession;

// Watching together. Thin Qt face over sync/ + network/ (the portable core).
class Session : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    // "off" | "starting" | "open" (hosting, nobody here yet) | "joining" | "together" | "reconnecting"
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    Q_PROPERTY(bool active READ active NOTIFY stateChanged)       // anything but "off"
    Q_PROPERTY(bool isHost READ isHost NOTIFY stateChanged)
    Q_PROPERTY(QString code READ code NOTIFY stateChanged)        // "K7M2-QX4P"
    Q_PROPERTY(QString inviteLink READ inviteLink NOTIFY inviteChanged)
    // Host: the same invite for a friend with SyncPlay 1.x or the Android app. It holds one
    // address: the router's when it opened a way in (reach "direct" is "ready"), otherwise this
    // network's, which only works for people at home. Empty when there is none.
    Q_PROPERTY(QString inviteLink1x READ inviteLink1x NOTIFY inviteChanged)
    Q_PROPERTY(QString roomName READ roomName NOTIFY stateChanged) // "Sara's room"
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)      // why the last attempt ended; full sentence
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged) // one short line for the pill
    // How people get in, for the room screen. [{kind: "lan"|"internet"|"direct", state:
    // "ready"|"working"|"failed"|"off", text}] text says what it means / what to do.
    Q_PROPERTY(QVariantList reach READ reach NOTIFY reachChanged)
    Q_PROPERTY(QString via READ via NOTIFY statusChanged)         // guest: "Same network", "Direct over the internet"
    Q_PROPERTY(bool encrypted READ encrypted NOTIFY statusChanged)

    Q_PROPERTY(PeerModel* peers READ peers CONSTANT)              // everyone, me included
    Q_PROPERTY(int peopleCount READ peopleCount NOTIFY peopleChanged) // me included; 1 when alone
    Q_PROPERTY(ChatModel* chat READ chat CONSTANT)

    // "synced" | "adjusting" | "waiting" | "none"
    Q_PROPERTY(QString syncState READ syncState NOTIFY syncChanged)
    Q_PROPERTY(double driftMs READ driftMs NOTIFY syncChanged)
    Q_PROPERTY(bool canControl READ canControl NOTIFY controlChanged) // I may pause/seek
    // Same file check. "none" | "checking" | "same" | "different" | "missing" (host plays, I have nothing)
    Q_PROPERTY(QString fileState READ fileState NOTIFY fileStateChanged)
    Q_PROPERTY(QString hostMediaTitle READ hostMediaTitle NOTIFY fileStateChanged)
    Q_PROPERTY(bool canWatchHostFile READ canWatchHostFile NOTIFY fileStateChanged)

    // Lobby
    Q_PROPERTY(bool ready READ ready WRITE setReady NOTIFY readyChanged)
    Q_PROPERTY(bool everyoneReady READ everyoneReady NOTIFY peopleChanged)
    Q_PROPERTY(int countdown READ countdown NOTIFY countdownChanged) // 3,2,1; 0 = none

    // Rooms seen on this network: [{name, title, people, address}]
    Q_PROPERTY(QVariantList nearbyRooms READ nearbyRooms NOTIFY nearbyRoomsChanged)
    Q_PROPERTY(bool lookingNearby READ lookingNearby WRITE setLookingNearby NOTIFY nearbyRoomsChanged)
    Q_PROPERTY(QVariantList networkInterfaces READ networkInterfaces NOTIFY reachChanged) // [{name, address}]

    // Host: people on this network asking to come in, oldest first: [{pid, name}].
    // Show "Nima wants to join" and call answerKnock for each.
    Q_PROPERTY(QVariantList knocks READ knocks NOTIFY knocksChanged)
    // The app closed while hosting, less than 10 minutes ago: {name, title, people, minutesLeft}.
    // Empty otherwise. Offer reopenRoom() / forgetRoom(); nothing happens by itself.
    Q_PROPERTY(QVariantMap lastRoom READ lastRoom NOTIFY lastRoomChanged)

public:
    static Session* instance();
    static Session* create(QQmlEngine*, QJSEngine*);
    ~Session() override;

    QString state() const; bool active() const; bool isHost() const; QString code() const;
    QString inviteLink() const; QString roomName() const; QString error() const; QString statusText() const;
    QVariantList reach() const; QString via() const; bool encrypted() const;
    PeerModel* peers() const; int peopleCount() const; ChatModel* chat() const;
    QString syncState() const; double driftMs() const; bool canControl() const;
    QString fileState() const; QString hostMediaTitle() const; bool canWatchHostFile() const;
    bool ready() const; void setReady(bool on); bool everyoneReady() const; int countdown() const;
    QVariantList nearbyRooms() const; bool lookingNearby() const; void setLookingNearby(bool on);
    QVariantList networkInterfaces() const;

    Q_INVOKABLE void host();
    // Host: the people here stay; the old code and invites stop working. Toasts what happened.
    Q_INVOKABLE void newCode();
    // Accepts a code (any case, spaces or dashes), a room password, a syncplay:// or web
    // invite link, a 1.x "ws://host:port" + code, or an entry of nearbyRooms (its address).
    Q_INVOKABLE void join(const QString& text);
    // For the join box while typing: {valid, kind: "code"|"link"|"password"|"", hint}
    Q_INVOKABLE QVariantMap inspect(const QString& text) const;
    Q_INVOKABLE void joinNearby(const QString& address, const QString& code);
    Q_INVOKABLE void leave();
    Q_INVOKABLE void copyInvite();          // copies and toasts; a guest shares the room's code
    // Host: the link for Android and SyncPlay 1.x. May ask the router for a port and look up our
    // public address, so it can take some seconds. Copies the best link there is and toasts what
    // the friend can do with it.
    Q_INVOKABLE void copyInvite1x() { emit invite1xAsked(); }
    Q_INVOKABLE void startTogether();       // host: 3-2-1 on every screen, then play
    Q_INVOKABLE void watchHostFile();       // stream the host's file instead of having a copy
    Q_INVOKABLE void react(const QString& emoji);
    Q_INVOKABLE void removePeer(int id);    // host
    // Answer to streamOffered.
    Q_INVOKABLE void acceptStream(const QString& url);
    // Both answer with a toast when nothing else would be seen, in every state.
    Q_INVOKABLE void resync();              // "I'm out of step": jump to the host now
    Q_INVOKABLE void retryInternet();       // host: failed ways in; guest: the lost connection
    Q_INVOKABLE void answerKnock(const QString& pid, bool allow) { emit knockAnswered(pid, allow); }
    Q_INVOKABLE void reopenRoom() { emit lastRoomAnswered(true); }  // same code, same people can return
    Q_INVOKABLE void forgetRoom() { emit lastRoomAnswered(false); }
    // Blocks for at most waitMs so the router mapping and goodbyes go out.
    void shutdown(int waitMs);

    QVariantList knocks() const { return m_knocks; }
    QVariantMap lastRoom() const { return m_lastRoom; }
    QString inviteLink1x() const { return m_inviteLink1x; }

    // --- For Voice (C++, GUI thread). Null until the first room, then the same object until
    // shutdown(). Session owns the core's callbacks: never call setEvents or set...Callback.
    SyncSession* core() const { return m_core; }
    void setSpeaking(const QStringList& pids); // who is talking right now, my own pid included

    // --- For Control.
    QString hostName() const;      // "Sara"; "The host" when unknown
    void setScrubbing(bool on);    // host drags the seek bar: nobody else follows until it lands
    void ownMediaChosen();         // opening something myself ends watching the host's copy
    bool cancelCountdown();        // host presses pause during 3-2-1; false when none is running

signals:
    void stateChanged(); void inviteChanged(); void statusChanged(); void reachChanged();
    void peopleChanged(); void syncChanged(); void controlChanged(); void fileStateChanged();
    void readyChanged(); void countdownChanged(); void nearbyRoomsChanged();
    // Someone sent an emoji over the film.
    void reactionShown(const QString& emoji, const QString& sender);
    // The host plays a web video. Ask before opening it.
    void streamOffered(const QString& url, const QString& sender);
    // "Sara paused", "Nima jumped to 58:12": shown briefly over the film.
    void remoteAction(const QString& who, const QString& text);
    void knocksChanged(); void lastRoomChanged();

    // --- For Voice, straight from the core.
    void rosterChanged();                                         // core()->roster() has news
    void voicePacket(const QString& pid, const QByteArray& frame); // 2 bytes sequence, then Opus
    void legacyCall(bool on);                                     // a 1.x peer started / ended its call
    void legacyVoice(const QByteArray& pcm);                      // s16 48 kHz mono from a 1.x peer

    // Internal: the invokables above, delivered to the private part.
    void knockAnswered(const QString& pid, bool allow);
    void lastRoomAnswered(bool reopen);
    void invite1xAsked();

private:
    explicit Session(QObject* parent = nullptr);
    struct Private;
    std::unique_ptr<Private> d;
    SyncSession* m_core = nullptr;
    QVariantList m_knocks;
    QVariantMap m_lastRoom;
    QString m_inviteLink1x;
    friend class Control;
    friend class ChatModel;
};
