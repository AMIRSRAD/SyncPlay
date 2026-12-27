#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class VoiceEngine;

// What a call needs from the rest of the app. The end of Voice.cpp connects it to the real
// Session, player and toasts; the tests play the room themselves. All on the GUI thread.
struct VoiceWorld {
    struct Person {
        std::string pid;
        bool self = false, v2 = false, away = false, inCall = false;
    };
    std::function<bool()> inRoom;
    std::function<bool()> reconnecting;
    std::function<std::vector<Person>()> roster;
    std::function<std::string()> selfPid;
    std::function<void(bool on, bool muted)> sendCall;
    std::function<void(const std::vector<uint8_t>& frame)> sendVoice; // 2 bytes sequence, then Opus
    std::function<void(bool on)> sendLegacyCall;
    std::function<void(const std::vector<uint8_t>& pcm)> sendLegacyVoice;
    std::function<void(const QStringList& pids)> speaking;
    std::function<void(const QString& text, const QString& kind)> toast;
    std::function<void(double factor)> duckFilm;
    std::function<std::unique_ptr<VoiceEngine>()> engine;
};

// Voice call for the room. Group calls between 2.x peers; 1:1 with 1.x peers.
class Voice : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY changed)  // in a room with someone who can talk
    Q_PROPERTY(QString why READ why NOTIFY changed)           // sentence when not available
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool someoneCalling READ someoneCalling NOTIFY changed) // others talk, I have not joined
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY changed)
    Q_PROPERTY(bool talking READ talking NOTIFY levelChanged) // my voice is going out now
    Q_PROPERTY(double level READ level NOTIFY levelChanged)   // microphone 0..1, also for the settings test
    Q_PROPERTY(QVariantList microphones READ microphones NOTIFY devicesChanged) // [{id, label}]
    Q_PROPERTY(bool testing READ testing WRITE setTesting NOTIFY changed) // settings: meter without a call
    // Sentence while something is wrong with the sound devices during a call or test, else "".
    // The call goes on: without a microphone you still hear the others.
    Q_PROPERTY(QString problem READ problem NOTIFY changed)

public:
    static Voice* instance();
    static Voice* create(QQmlEngine*, QJSEngine*);
    ~Voice() override;
    bool available() const; QString why() const; bool active() const; bool someoneCalling() const;
    bool muted() const; void setMuted(bool on); bool talking() const; double level() const;
    QVariantList microphones() const; bool testing() const; void setTesting(bool on);

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    // The talk key went down / up. Only matters while Settings.pushToTalk is on; `muted` then
    // simply follows the key.
    Q_INVOKABLE void pushToTalk(bool held);

    QString problem() const { return m_problem; }

    // From the room, see the end of Voice.cpp.
    void roomChanged();
    void receive(const QString& pid, const QByteArray& frame); // 2 bytes sequence, then Opus
    void receiveLegacy(const QByteArray& pcm);
    void legacyCall(bool on);

    explicit Voice(VoiceWorld world, QObject* parent = nullptr); // the app uses instance()

signals:
    void changed(); void levelChanged(); void devicesChanged();

private:
    explicit Voice(QObject* parent = nullptr); // only the UI demo's stand-in has this one
    struct Private;
    std::unique_ptr<Private> d;
    QString m_problem;
    friend class Session;
};
