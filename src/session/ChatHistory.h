#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSize>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <functional>

// One line of the chat, as ChatModel keeps it and as it is stored.
struct ChatRow {
    enum Kind : quint8 { Text, System, File, Image, Day };
    struct Reaction {
        QString emoji;
        QStringList who; // names, mine not included
        bool mine = false;
    };
    Kind kind = Text;
    bool self = false;
    bool first = true;      // first of a run by the same person
    bool rtl = false, big = false, times = false;
    bool outgoing = false;  // a file or picture I send
    bool legacy = false;    // id made up here: the sender's app gave none
    QString id, pid, sender, text;
    qint64 at = 0;          // ms since 1970
    double film = -1.0;
    QString replyId, replySender, replyText;
    QList<Reaction> reactions;
    // files and pictures
    QString fileName, path, share, state;
    QString shareFrom;      // the name that came with the file, to compare with the message's
    qint64 size = 0;
    double progress = 0.0;
    QSize imageSize;
    // made when first shown
    mutable QString rich;
    mutable bool richReady = false;
};

// Chat on disk: one file per room, one JSON object per line, only ever appended to. A damaged
// line loses that line. The file name is a keyed hash, so neither the room code nor the friend's
// name can be read from the folder. All disk work happens on one worker thread, in order.
class ChatHistory : public QObject {
    Q_OBJECT
public:
    static constexpr int kMaxRows = 5000;                  // per room; the oldest go first
    static constexpr qint64 kMaxBytes = 8 * 1024 * 1024;

    explicit ChatHistory(const QString& folder, QObject* parent = nullptr);
    ~ChatHistory() override;

    // Starts writing to that room's file and hands over what it holds. roomKey is any text that
    // stays the same for the same friends; it is never stored. isCode: it came from a room code,
    // which is short enough to guess, so hashing it is made slow.
    void open(const QString& roomKey, bool isCode, std::function<void(QList<ChatRow>)> loaded);
    bool isOpen() const { return !m_key.isEmpty(); }
    void close(); // writes what is waiting

    void add(const ChatRow& row);
    void reaction(const QString& id, const QString& emoji, bool on, const QString& who, bool mine);
    void fileState(const ChatRow& row); // a transfer ended
    void forget(const QString& id);     // that line goes on under another id

    void removeRoom(); // this room's file; keeps recording afterwards
    void removeAll();
    void flush(int waitMs = 0); // waitMs > 0 blocks until it is on disk

    static QList<ChatRow> parse(const QByteArray& data, int* damaged = nullptr);
    static QByteArray line(const ChatRow& row);

private:
    void write(const QJsonObject& o);
    struct Disk;
    std::shared_ptr<Disk> m_disk; // used on the worker only
    QThreadPool m_worker;
    QTimer m_timer;
    QByteArray m_waiting;
    QString m_key;
    int m_generation = 0;
};
