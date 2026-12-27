import QtQuick
import QtQuick.Window
import SyncPlay

// The last messages over the film, and a place to answer without leaving full screen.
Item {
    id: root
    property bool shown: true            // controls visible: the composer shows too
    property bool popupsOnly: false      // chat hidden: only new messages, no composer
    readonly property bool busy: !popupsOnly && composer.busy
    readonly property alias composer: composer
    height: col.height
    Column {
        id: col
        width: parent.width
        spacing: 10
        ListModel { id: recent }
        Repeater {
            model: recent
            Glass {
                id: bubble
                required property string who; required property string words; required property color tone; required property bool rtl
                radius: 14; shadow: 0; tint: Theme.panel
                width: Math.min(root.width, line.implicitWidth + 28); height: line.implicitHeight + 18
                Text {
                    id: line
                    x: 14; y: 9; width: Math.min(implicitWidth, root.width - 28)
                    wrapMode: Text.Wrap; textFormat: Text.StyledText; maximumLineCount: 3; elide: Text.ElideRight
                    font.family: Theme.family; font.pixelSize: 16; color: Theme.ink; linkColor: Theme.accentInk
                    text: `<b><font color="${Theme.dark ? bubble.tone : Theme.ink}">${bubble.who}</font></b>&nbsp; ${bubble.words}`
                    onLinkActivated: url => url.startsWith("t:") ? Control.seek(Number(url.slice(2))) : (root.Window.window as Main).links.follow(url)
                }
                NumberAnimation on opacity { from: 0; to: 1; duration: Theme.ms(200) }
            }
        }
        Row {
            spacing: 10
            opacity: root.shown || composer.busy ? 1 : 0
            visible: opacity > 0 && !root.popupsOnly
            Behavior on opacity { NumberAnimation { duration: Theme.ms(220) } }
            Glass { width: Math.max(300, root.width - 250); height: composer.height + 12; radius: 20; shadow: 0
                    anchors.bottom: parent.bottom
                    Composer { id: composer; overFilm: true; x: 6; y: 6; width: parent.width - 12 } }
            Glass { width: 236; height: 64; radius: 20; shadow: 0; anchors.bottom: parent.bottom
                    EmojiRow { anchors { fill: parent; margins: 10 } } }
        }
    }
    function esc(s) { return s.replace(/&/g, "&amp;").replace(/</g, "&lt;") }
    function push(row) {
        const m = Session.chat.at(row)
        if (!m || m.kind === "day" || m.kind === "system") return
        recent.append({ who: esc(m.isSelf ? qsTr("You") : m.sender), words: m.kind === "file" ? esc(m.fileName) : m.kind === "image" ? qsTr("sent a picture") : m.richText,
                        tone: String(m.isSelf ? Theme.accentInk : m.color), rtl: !!m.rightToLeft, at: Date.now() })
        while (recent.count > 3) recent.remove(0)
    }
    // Messages fade out by themselves while the controls are hidden.
    Timer { interval: 1000; repeat: true; running: root.visible && recent.count > 0 && (!root.shown || root.popupsOnly)
            onTriggered: { while (recent.count && Date.now() - recent.get(0).at > 9000) recent.remove(0) } }
    function refill() { recent.clear(); if (popupsOnly) return; for (let i = Math.max(0, Session.chat.count - 3); i < Session.chat.count; ++i) push(i) }
    onVisibleChanged: if (visible) refill()
    onPopupsOnlyChanged: refill()
    onShownChanged: if (shown && visible && recent.count === 0) refill()
    Component.onCompleted: if (visible) refill()
    Connections { target: Session.chat; enabled: root.visible
        function onMessageAdded(row) { if (!(root.popupsOnly && Session.chat.at(row).isSelf)) root.push(row) } }
}
