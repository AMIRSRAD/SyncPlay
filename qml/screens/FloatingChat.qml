import QtQuick
import QtQuick.Window
import SyncPlay

// New messages over the film. They leave again by themselves; writing happens on the line below them.
Item {
    id: root
    property bool writing: false         // the last messages stay while an answer is being written
    property bool popupsOnly: false      // chat hidden: only what others say
    readonly property bool speaking: recent.count > 0 || !popupsOnly && Session.chat.typing.length > 0
    signal openChat
    height: col.height
    Column {
        id: col
        width: parent.width
        spacing: 8
        ListModel { id: recent }
        Repeater {
            model: recent
            Glass {
                id: bubble
                required property string who; required property string words; required property color tone; required property bool old
                radius: 14; shadow: 0; tint: Theme.panel
                width: Math.min(root.width, line.implicitWidth + 28); height: line.implicitHeight + 16
                opacity: 0
                Component.onCompleted: opacity = Qt.binding(() => old ? 0 : 1)
                Behavior on opacity { NumberAnimation { duration: Theme.ms(260) } }
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.openChat() }   // the whole conversation
                Text {
                    id: line
                    x: 14; y: 8; width: Math.min(implicitWidth, root.width - 28)
                    wrapMode: Text.Wrap; textFormat: Text.StyledText; maximumLineCount: 3; elide: Text.ElideRight
                    font.family: Theme.family; font.pixelSize: Settings.chatTextSize; color: Theme.ink; linkColor: Theme.accentInk
                    text: `<b><font color="${Theme.dark ? bubble.tone : Theme.ink}">\u2068${bubble.who}\u2069</font></b>&nbsp; \u2068${bubble.words}\u2069`   // each in its own direction
                    onLinkActivated: url => url.startsWith("t:") ? Control.seek(Number(url.slice(2))) : (root.Window.window as Main).links.follow(url)
                }
            }
        }
        Glass {
            visible: !root.popupsOnly && Session.chat.typing.length > 0
            radius: 14; shadow: 0; tint: Theme.panel
            width: typing.implicitWidth + 28; height: 34
            Typing { id: typing; x: 14; y: 4; ink: Theme.ink2 }
        }
    }
    function esc(s) { return s.replace(/&/g, "&amp;").replace(/</g, "&lt;") }
    function push(row) {
        const m = Session.chat.at(row)
        if (!m || m.kind === "day" || m.kind === "system") return
        recent.append({ who: esc(m.isSelf ? qsTr("You") : m.sender), words: m.kind === "file" ? esc(m.fileName) : m.kind === "image" ? qsTr("sent a picture") : m.richText,
                        tone: String(m.isSelf ? Theme.accentInk : m.color), file: m.kind === "file" ? m.fileName : "", at: Date.now(), old: false })
        while (recent.count > 3) recent.remove(0)
    }
    function refill() { recent.clear(); if (popupsOnly) return; for (let i = Math.max(0, Session.chat.count - 3); i < Session.chat.count; ++i) push(i) }
    Timer { interval: 500; repeat: true; running: root.visible && recent.count > 0 && !root.writing
            onTriggered: {
                const now = Date.now()
                while (recent.count && now - recent.get(0).at > 8900) recent.remove(0)
                for (let i = 0; i < recent.count; ++i) if (now - recent.get(i).at > 8400) recent.setProperty(i, "old", true)
            } }
    onWritingChanged: if (writing) refill(); else for (let i = 0; i < recent.count; ++i) recent.setProperty(i, "at", Date.now())
    onVisibleChanged: if (visible) refill(); else recent.clear()
    onPopupsOnlyChanged: refill()
    Component.onCompleted: if (visible) refill()
    Connections { target: Session.chat; enabled: root.visible
        // A picture may first look like a file, until the message to it arrives.
        function onDataChanged(from) {
            const m = Session.chat.at(from.row)
            if (m?.kind === "image") for (let i = 0; i < recent.count; ++i) if (recent.get(i).file && recent.get(i).file === m.fileName) { recent.setProperty(i, "words", qsTr("sent a picture")); recent.setProperty(i, "file", "") }
        }
        function onMessageAdded(row) { if (!(root.popupsOnly && Session.chat.at(row).isSelf)) root.push(row) } }
}
