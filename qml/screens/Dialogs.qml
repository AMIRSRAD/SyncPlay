import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Questions that need an answer: invites, streams, people asking to come in.
Item {
    id: root
    readonly property bool anyOpen: invite.opened || stream.opened || link.opened || keyList.opened || knock.opened
    signal joining
    function askLink(text) { linkField.text = text ?? ""; link.open(); Qt.callLater(() => { linkField.input.forceActiveFocus(); linkField.input.selectAll() }) }
    function showKeys() { keyList.opened ? keyList.close() : keyList.open() }
    function test(which) {
        if (which === "invite") { invite.show("K7M2-QX4P", "192.168.1.20", "", true) }
        else if (which === "stream") { stream.url = "https://www.youtube.com/watch?v=aqz-KE-bpKQ"; stream.who = "Sara"; stream.open() }
        else if (which === "link") askLink(""); else if (which === "keys") showKeys()
    }
    component Words: Txt { width: parent?.width ?? 0; wrapMode: Text.WordWrap; color: Theme.ink2; font.pixelSize: 16; lineHeight: 1.2 }
    component Answers: Row { spacing: 12; topPadding: 26; layoutDirection: Qt.RightToLeft; width: parent?.width ?? 0 }

    Sheet {
        id: invite
        property string code; property string where; property string address; property bool leaving
        function show(c, w, l, leave) { code = c; where = w; address = l; leaving = leave; open() }
        title: qsTr("Join this room?"); cardWidth: 480
        Words { text: (invite.where ? qsTr("Code %1 at %2.").arg(invite.code).arg(invite.where) : qsTr("Code %1.").arg(invite.code)) + " " + qsTr("The host decides what plays on this computer while you are in the room.") }
        Words { visible: invite.leaving; topPadding: 10; text: qsTr("You will leave the room you are in now."); color: Theme.warn }
        Answers {
            Btn { kind: "primary"; text: qsTr("Join"); onClicked: { invite.close(); Session.join(invite.address || invite.code); root.joining() } }
            Btn { text: qsTr("Not now"); onClicked: invite.close() }
        }
        Connections { target: App; function onInviteReceived(code, where, link, willLeave) { invite.show(code, where, link, willLeave) } }
    }
    Sheet {
        id: stream
        property string url; property string who
        title: qsTr("%1 plays a web video").arg(who); cardWidth: 520
        Words { text: qsTr("Open it here too?") }
        Words { topPadding: 10; text: stream.url; color: Theme.ink; font.weight: Font.Medium; wrapMode: Text.WrapAnywhere; maximumLineCount: 3; elide: Text.ElideRight }
        Answers {
            Btn { kind: "primary"; text: qsTr("Open"); onClicked: { stream.close(); Session.acceptStream(stream.url) } }
            Btn { text: qsTr("No thanks"); onClicked: stream.close() }
        }
        Connections { target: Session; function onStreamOffered(url, sender) { stream.url = url; stream.who = sender; stream.open() }
                      function onStateChanged() { if (!Session.active) stream.close() } }
    }
    Sheet {
        id: link
        title: qsTr("Open a link"); cardWidth: 560
        Field { id: linkField; placeholder: "https://"; hint: qsTr("A YouTube page or another video site, a direct video link, or a live stream"); onAccepted: if (go.enabled) go.clicked() }
        Answers {
            Btn { id: go; kind: "primary"; text: Session.active && Session.isHost ? qsTr("Play for everyone") : qsTr("Play"); enabled: /^[a-z]+:\/\/./i.test(linkField.text.trim())
                  onClicked: { link.close(); Control.open(linkField.text.trim()) } }
            Btn { text: qsTr("Cancel"); onClicked: link.close() }
        }
    }
    Sheet {
        id: knock
        readonly property var first: (Session.knocks ?? [])[0] ?? null
        onFirstChanged: first ? open() : close()
        closable: false; cardWidth: 440
        title: qsTr("%1 wants to join").arg((first?.name ?? "").length > 36 ? first.name.slice(0, 34) + "…" : first?.name ?? "")
        Words { text: qsTr("They found your room on this network.") }
        Answers {
            Btn { kind: "primary"; text: qsTr("Let them in"); onClicked: Session.answerKnock(knock.first.pid, true) }
            Btn { text: qsTr("No"); onClicked: Session.answerKnock(knock.first.pid, false) }
        }
    }
    Sheet {
        id: keyList
        title: qsTr("Keyboard shortcuts"); cardWidth: 780
        Grid {
            width: parent.width; columns: 2; columnSpacing: 44; rowSpacing: 0
            Repeater {
                model: [[qsTr("Space"), qsTr("Play or pause")], ["F", qsTr("Full screen")], ["← →", qsTr("Back or forward %1 seconds").arg(Settings.seekStep)], ["C", qsTr("Where the chat is")],
                    ["Ctrl ← →", qsTr("10 seconds")], ["Enter", qsTr("Write a message")], ["Shift ← →", qsTr("1 minute")], ["V", qsTr("Mute yourself in a call")], ["↑ ↓", qsTr("Volume, with Ctrl twice as fast")], ["R", qsTr("The room")],
                    ["M", qsTr("Sound off or on")], ["L", qsTr("Up next")], ["S", qsTr("Next subtitle")], ["N  P", qsTr("Next or previous film")], ["D", qsTr("Next sound track")], ["Ctrl+O", qsTr("Open a file")],
                    [", .", qsTr("One picture back or forward")], ["Ctrl+U", qsTr("Open a link")], ["[ ]", qsTr("Slower or faster")], ["Ctrl+S", qsTr("Save this picture")], ["A", qsTr("Repeat a part")], ["I", qsTr("Playback details")],
                    ["0 – 9", qsTr("Jump through the film")], ["B", qsTr("Hold to talk, when switched on")],
                    ["Backspace", qsTr("Normal speed")], ["Ctrl+V", qsTr("Play a copied link")], ["Ctrl+,", qsTr("Settings")], ["F11  Esc", qsTr("Full screen on, and off")],
                    [qsTr("Click"), qsTr("Play or pause")], [qsTr("Twice"), qsTr("Full screen")], [qsTr("Wheel"), qsTr("Volume")], [qsTr("Right"), qsTr("Everything else")]]
                Item { required property var modelData; width: (parent.width - 44) / 2; height: 34
                    Rectangle { width: k.width + 18; height: 28; radius: 8; color: Theme.fill; anchors.verticalCenter: parent.verticalCenter; Txt { id: k; anchors.centerIn: parent; text: modelData[0]; font.pixelSize: 13; font.weight: Font.Bold } }
                    Txt { x: 104; width: parent.width - 104; text: modelData[1]; font.pixelSize: 15; anchors.verticalCenter: parent.verticalCenter } }
            }
        }
    }
}
