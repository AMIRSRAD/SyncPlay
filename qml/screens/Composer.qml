import QtQuick
import SyncPlay
import QtQuick.Controls.Basic
import QtQuick.Window

Column {
    id: root
    property bool slim: false            // one line, in the control bar
    readonly property Main win: Window.window as Main
    readonly property bool busy: input.activeFocus || picker.opened
    property string replyId; property string replyWho; property string replyText
    property color ink: slim ? Theme.ink : Theme.chatInk
    property color ink2: slim ? Theme.ink2 : Theme.chatInk2
    spacing: 6
    function replyTo(id, who, text) { replyId = id; replyWho = who; replyText = text; input.forceActiveFocus() }
    function focusInput() { input.forceActiveFocus() }
    // A hidden box must not keep the keyboard: the keys would go on writing into it.
    onVisibleChanged: if (visible) input.text = win.draft; else if (input.activeFocus) win.rest()
    function submit() {
        const t = input.text.trim()
        if (!t) return
        Session.chat.send(t, replyId)
        input.clear(); replyId = ""
    }
    Item {
        visible: root.replyId && !root.slim; width: parent.width; height: visible ? 34 : 0
        Txt { anchors { left: parent.left; right: x.left; leftMargin: 10; verticalCenter: parent.verticalCenter }
              text: qsTr("Replying to %1: %2").arg(root.replyWho).arg(root.replyText); font.pixelSize: 14; color: root.ink2 }
        IconBtn { id: x; anchors.right: parent.right; size: 32; iconSize: 14; name: "close"; label: qsTr("Cancel reply"); ink: root.ink; onClicked: root.replyId = "" }
    }
    Item {
        id: box
        readonly property real gap: 2
        readonly property real button: 40
        width: parent.width; height: root.slim ? 44 : Math.max(44, Math.min(128, input.implicitHeight))
        IconBtn { id: plus; size: box.button; x: box.gap; anchors { bottom: parent.bottom; bottomMargin: box.gap } name: "plus"; label: qsTr("Send a picture or file"); ink: root.ink; onClicked: more.open() }
        Flickable {
            anchors { left: plus.right; leftMargin: 4; right: smile.left; top: parent.top; bottom: parent.bottom }
            clip: true; contentHeight: input.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            TextArea.flickable: TextArea {
                id: input
                placeholderText: qsTr("Message everyone")
                font.family: Theme.family; font.pixelSize: 16
                color: root.ink; placeholderTextColor: root.ink2
                selectionColor: Theme.accent; selectedTextColor: Theme.accentText
                wrapMode: TextArea.Wrap; textFormat: TextEdit.PlainText
                leftPadding: 4; rightPadding: 4; topPadding: 11; bottomPadding: 11
                background: null; selectByMouse: true
                Accessible.name: placeholderText
                onTextChanged: { if (!root.visible) return; root.win.draft = text; if (activeFocus && text) Session.chat.userTyping() }
                Keys.onShortcutOverride: e => e.accepted = e.key === Qt.Key_Escape   // before the window's own Esc
                Keys.onPressed: e => {
                    if ((e.key === Qt.Key_Return || e.key === Qt.Key_Enter) && !(e.modifiers & Qt.ShiftModifier)) { root.submit(); e.accepted = true }
                    else if (e.key === Qt.Key_Escape) { if (root.replyId) root.replyId = ""; else Window.window.rest(); e.accepted = true }
                    else if (e.matches(StandardKey.Paste) && App.pasteImageToChat()) e.accepted = true
                }
            }
        }
        IconBtn { id: smile; size: box.button; anchors { right: send.left; bottom: parent.bottom; bottomMargin: box.gap } name: "smile"; label: qsTr("Emoji"); ink: root.ink; onClicked: picker.opened ? picker.close() : picker.open()
                  EmojiPicker { id: picker; y: -height - 10; x: -width + 60; onPicked: e => input.insert(input.cursorPosition, e) } }
        IconBtn { id: send; size: box.button; anchors { right: parent.right; rightMargin: box.gap; bottom: parent.bottom; bottomMargin: box.gap } name: "send"; iconSize: 18; label: qsTr("Send"); radius: Math.min(12, Theme.radiusM)
                  ink: input.text.trim() ? (root.slim || Theme.t.self === undefined ? Theme.accentInk : Theme.self) : root.ink2   // lights up when there is something to send
                  onClicked: { if (input.text.trim()) root.submit(); else input.forceActiveFocus() } }
        PopMenu {
            id: more
            y: -height - 8
            MenuRow { symbol: "image"; text: qsTr("Picture or file"); onTriggered: App.pickChatFile() }
            MenuRow { symbol: "moment"; text: qsTr("This moment of the film"); enabled: Player.hasVideo; onTriggered: Session.chat.sendMoment() }
        }
    }
}
