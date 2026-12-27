import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

Column {
    id: root
    property bool overFilm: false        // floating chat: shorter, no reply preview card
    readonly property bool busy: input.activeFocus || picker.opened
    property string replyId; property string replyWho; property string replyText
    property color ink: overFilm ? Theme.ink : Theme.chatInk
    property color ink2: overFilm ? Theme.ink2 : Theme.chatInk2
    spacing: 6
    function replyTo(id, who, text) { replyId = id; replyWho = who; replyText = text; input.forceActiveFocus() }
    function focusInput() { input.forceActiveFocus() }
    function submit() {
        const t = input.text.trim()
        if (!t) return
        Session.chat.send(t, replyId)
        input.clear(); replyId = ""
    }
    Item {
        visible: root.replyId; width: parent.width; height: visible ? 34 : 0
        Txt { anchors { left: parent.left; right: x.left; leftMargin: 10; verticalCenter: parent.verticalCenter }
              text: qsTr("Replying to %1: %2").arg(root.replyWho).arg(root.replyText); font.pixelSize: 14; color: root.ink2 }
        IconBtn { id: x; anchors.right: parent.right; size: 32; iconSize: 14; name: "close"; label: qsTr("Cancel reply"); ink: root.ink; onClicked: root.replyId = "" }
    }
    Item {
        width: parent.width; height: Math.max(52, Math.min(132, input.implicitHeight + 8))
        Rectangle { anchors.fill: parent; radius: Math.min(16, Theme.radiusM + 3); color: Theme.framed && Theme.t.chat === "#ff8fb1" ? "#ffffff" : Theme.field
                    border.width: Theme.framed ? 1 : 0; border.color: Theme.line }
        IconBtn { id: plus; x: 4; anchors { bottom: parent.bottom; bottomMargin: 4 } name: "plus"; label: qsTr("Send a picture or file"); ink: root.ink; onClicked: more.open() }
        Flickable {
            anchors { left: plus.right; right: smile.left; top: parent.top; bottom: parent.bottom; topMargin: 4; bottomMargin: 4 }
            clip: true; contentHeight: input.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            TextArea.flickable: TextArea {
                id: input
                placeholderText: root.overFilm ? qsTr("Say something") : qsTr("Message everyone")
                font.family: Theme.family; font.pixelSize: 16
                color: Theme.framed && Theme.t.chat === "#ff8fb1" ? Theme.ink : root.ink; placeholderTextColor: root.ink2
                selectionColor: Theme.accent; selectedTextColor: Theme.accentText
                wrapMode: TextArea.Wrap; textFormat: TextEdit.PlainText
                leftPadding: 4; rightPadding: 4; topPadding: 11; bottomPadding: 11
                background: null; selectByMouse: true
                Accessible.name: placeholderText
                onTextChanged: if (text) Session.chat.userTyping()
                Keys.onPressed: e => {
                    if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && !(e.modifiers & Qt.ShiftModifier)) { root.submit(); e.accepted = true }
                    else if (e.key === Qt.Key_Escape) { if (root.replyId) root.replyId = ""; else Window.window.rest(); e.accepted = true }
                    else if (e.matches(StandardKey.Paste) && App.pasteImageToChat()) e.accepted = true
                }
            }
        }
        IconBtn { id: smile; anchors { right: send.left; bottom: parent.bottom; bottomMargin: 4 } name: "smile"; label: qsTr("Emoji"); ink: root.ink; onClicked: picker.opened ? picker.close() : picker.open()
                  EmojiPicker { id: picker; y: -height - 10; x: -width + 60; onPicked: e => input.insert(input.cursorPosition, e) } }
        IconBtn { id: send; anchors { right: parent.right; rightMargin: 4; bottom: parent.bottom; bottomMargin: 4 } name: "send"; iconSize: 18; label: qsTr("Send"); radius: Math.min(12, Theme.radiusM)
                  ink: Theme.accentText; fill: Theme.accent; fillHover: Qt.lighter(Theme.accent, 1.1); onClicked: { if (input.text.trim()) root.submit(); else input.forceActiveFocus() } }
        PopMenu {
            id: more
            y: -height - 8
            MenuRow { symbol: "image"; text: qsTr("Picture or file"); onTriggered: App.pickChatFile() }
            MenuRow { symbol: "moment"; text: qsTr("This moment of the film"); enabled: Player.hasVideo; onTriggered: Session.chat.sendMoment() }
        }
    }
}
