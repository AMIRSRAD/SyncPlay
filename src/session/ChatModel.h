#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QImage>
#include <QtQml/qqmlregistration.h>
#include <functional>
#include <memory>

// What the chat needs from the room it belongs to. Session provides it.
class ChatLink {
public:
    struct Message {
        QString id, pid, sender, text;
        double film = -1.0;
        QString replyId, replySender, replyText;
        QString image; // the share that carries the picture
    };
    virtual ~ChatLink() = default;
    virtual bool online() const = 0;                 // messages go out right now
    virtual bool someoneHere() const = 0;            // a file would reach somebody
    virtual bool send(const Message& message) = 0;
    virtual QString sendFile(const QString& path) = 0; // share id; empty = refused
    virtual void acceptFile(const QString& share, const QString& folder) = 0; // "" = Downloads
    virtual void declineFile(const QString& share) = 0;
    virtual QString fileOwner(const QString& share) const = 0; // pid, or "" when unknown
    virtual void react(const QString& msgId, const QString& emoji, bool on) = 0;
    virtual void typing(bool on) = 0;
    virtual void seen(const QString& msgId) = 0;
    virtual QString myName() const = 0;              // may be empty
    virtual double filmTime() const = 0;             // -1 = nothing open
    virtual double filmLength() const = 0;
    virtual void grabFrame(std::function<void(QImage)> done) = 0;
};

// Messages of the current room, oldest first. Kept on disk per room when
// Settings.keepChatHistory is on. QML: Session.chat
class ChatModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Session.chat")
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(int unread READ unread NOTIFY unreadChanged)
    // The first message that came while the chat was out of sight, for a "New" line above it; -1 =
    // none. Stays for some seconds after markRead(), and goes when I write or the room ends.
    Q_PROPERTY(int firstUnread READ firstUnread NOTIFY firstUnreadChanged)
    Q_PROPERTY(QStringList typing READ typing NOTIFY typingChanged)  // names, not me
    Q_PROPERTY(int seenBy READ seenBy NOTIFY seenChanged)            // how many saw my last message

public:
    enum Role {
        MsgIdRole = Qt::UserRole + 1,
        KindRole,          // "text" | "system" | "file" | "image" | "day" (date divider)
        SenderRole, IsSelfRole, ColorRole,
        FirstOfGroupRole,  // show avatar + name; false for a run of messages by the same person
        TextRole,          // plain text, for copying and accessibility
        RichTextRole,      // escaped HTML: links as <a href="https…">, film times as <a href="t:3492">
        RightToLeftRole,   // first strong character decides
        BigEmojiRole,      // 1-3 emoji and nothing else
        TimeRole,          // "21:04"
        FilmTimeRole,      // seconds into the film when sent, -1 unknown
        ReplySenderRole, ReplyTextRole, ReplyIdRole,
        ReactionsRole,     // [{emoji, count, mine, names}]
        // files and images
        FileNameRole, FileSizeRole, ProgressRole, // 0..1
        FileStateRole,     // "offered" (accept/decline) | "waiting" | "moving" | "done" | "failed" | "declined"
        FileUrlRole,       // file:/// once it can be shown or opened
        ImageSizeRole      // QSize when known, so the row never jumps
    };
    // QML role names: msgId kind sender isSelf color firstOfGroup text richText rightToLeft
    // bigEmoji time filmTime replySender replyText replyId reactions fileName fileSize progress
    // fileState fileUrl imageSize

    explicit ChatModel(QObject* parent = nullptr);
    ~ChatModel() override;
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    int unread() const;
    int firstUnread() const { return m_firstUnread; }
    QStringList typing() const;
    int seenBy() const;

    Q_INVOKABLE void send(const QString& text, const QString& replyToId = QString());
    Q_INVOKABLE void toggleReaction(const QString& msgId, const QString& emoji);
    Q_INVOKABLE void userTyping();                 // call on every edit; sending is throttled inside
    Q_INVOKABLE void sendFile(const QString& path); // images under 8 MB show inline
    Q_INVOKABLE void sendMoment();                 // current frame + time as an image message
    Q_INVOKABLE void acceptFile(const QString& msgId);
    Q_INVOKABLE void declineFile(const QString& msgId);
    Q_INVOKABLE void retryFile(const QString& msgId);
    Q_INVOKABLE void openFile(const QString& msgId);
    Q_INVOKABLE void showFile(const QString& msgId); // in Explorer
    Q_INVOKABLE void markRead();
    Q_INVOKABLE int indexOf(const QString& msgId) const;
    // Every saved chat with its pictures, and what is on the screen.
    Q_INVOKABLE void clearHistory();
    // Newest text messages that arrived while the chat was out of sight, for popups.
    Q_INVOKABLE QVariantMap at(int row) const;

    // --- Used by Session and by tests. GUI thread.
    struct Share {
        QString id, name, sender, path;
        qint64 size = 0, moved = 0;
        bool outgoing = false, done = false, failed = false;
    };
    void setLink(ChatLink* link);
    void beginRoom();                                       // empties the list
    // Brings back what was said with the same friends before (Settings.keepChatHistory).
    void openHistory(const QString& roomKey, bool isCode);
    void closeHistory();                                    // the user switched it off
    bool historyOpen() const;
    void endRoom(bool clear);
    void receive(const ChatLink::Message& message);
    void receiveReaction(const QString& msgId, const QString& emoji, bool on, const QString& pid, const QString& name);
    void receiveTyping(const QString& pid, const QString& name, bool on);
    void receiveSeen(const QString& pid, const QString& msgId);
    void receiveShare(const Share& share);
    void personJoined(const QString& name);
    void personLeft(const QString& pid, const QString& name);
    void addSystemLine(const QString& text);
    void backOnline();                                      // sends what was written while away
    void filmLengthChanged();
    void colorsChanged();
    void sendImage(const QImage& image);                    // clipboard
    void shutdown(int waitMs);

signals:
    void countChanged(); void unreadChanged(); void firstUnreadChanged(); void typingChanged(); void seenChanged();
    void messageArrived(int row); // from someone else
    // Said just now, mine included. Never for saved messages, unlike countChanged.
    void messageAdded(int row);

private:
    struct Private;
    std::unique_ptr<Private> d;
    int m_firstUnread = -1;
    friend class Session;
};
