import QtQuick
import SyncPlay
import QtQuick.Controls.Basic
import QtQuick.Window

Item {
    id: root
    signal invite
    readonly property alias composer: composer
    readonly property string names: {
        const n = []
        for (let i = 0; i < people.count; ++i) { const p = people.itemAt(i); if (p) n.push(p.isSelf ? qsTr("You") : p.name) }
        n.sort((a, b) => a === qsTr("You") ? -1 : b === qsTr("You") ? 1 : 0)
        return n.length > 1 ? qsTr("%1 and %2").arg(n.slice(0, -1).join(", ")).arg(n[n.length - 1]) : qsTr("Just you so far")
    }
    Repeater { id: people; model: Session.peers; Item { required property string name; required property bool isSelf } }
    MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; onWheel: w => w.accepted = true }
    Glass { anchors.fill: parent; tint: Theme.chat }

    // drag the edge to resize
    MouseArea {
        width: 10; height: parent.height; x: -5; cursorShape: Qt.SizeHorCursor
        property real start; property real from
        onPressed: m => { start = mapToGlobal(m.x, 0).x; from = Settings.chatWidth }
        onPositionChanged: m => { if (pressed) Settings.chatWidth = Math.max(300, Math.min(620, from + start - mapToGlobal(m.x, 0).x)) }
        onDoubleClicked: Settings.chatWidth = 384
    }

    Item {
        id: head
        width: parent.width; height: 70
        Column {
            anchors { left: parent.left; leftMargin: 20; right: buttons.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
            Txt { text: Session.roomName || qsTr("Chat"); color: Theme.chatInk; font.pixelSize: 19; font.family: Theme.display; font.weight: Math.max(600, Theme.displayWeight - 100); width: parent.width }
            Txt { text: root.names; color: Theme.chatInk2; font.pixelSize: 14; width: parent.width }
        }
        Row {
            id: buttons
            anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
            CallButton { ink: Theme.chatInk }
            IconBtn { visible: Voice.active; name: "hangup"; label: qsTr("Leave the call"); ink: Theme.danger; onClicked: Voice.stop() }
            IconBtn { name: "close"; iconSize: 17; label: qsTr("Hide the chat"); keys: "C"; ink: Theme.chatInk
                      onClicked: root.Window.window.setChatMode("hidden") }
        }
        Rectangle { anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: Theme.borderWidth; rightMargin: Theme.borderWidth } height: 1; color: Theme.line }
    }

    Rectangle {                          // the call goes on, but the microphone or speaker does not work
        id: trouble
        anchors { top: head.bottom; left: parent.left; right: parent.right; leftMargin: Theme.borderWidth; rightMargin: Theme.borderWidth }
        height: Voice.problem ? words.implicitHeight + 20 : 0; visible: height > 0; color: Theme.fill
        Icon { x: 18; anchors.verticalCenter: parent.verticalCenter; size: 17; weight: 2.2; name: "warn"; color: Theme.warn }
        Txt { id: words; x: 44; width: parent.width - 60; anchors.verticalCenter: parent.verticalCenter; text: Voice.problem; wrapMode: Text.WordWrap; font.pixelSize: 14; color: Theme.chatInk; Accessible.role: Accessible.AlertMessage }
    }
    ChatList {
        id: list
        anchors { top: trouble.bottom; bottom: typing.top; left: parent.left; right: parent.right; leftMargin: Theme.borderWidth; rightMargin: Theme.borderWidth }
        onReply: (id, who, text) => composer.replyTo(id, who, text)
    }
    Column {                             // nobody here yet
        visible: Session.peopleCount < 2 && Session.chat.count < 2
        anchors.centerIn: list; width: parent.width - 60; spacing: 14
        Icon { name: "people"; size: 34; color: Theme.chatInk2; anchors.horizontalCenter: parent.horizontalCenter }
        Txt { text: qsTr("Invite someone and everything you play here stays in step with them."); color: Theme.chatInk2; font.pixelSize: 15; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignHCenter; width: parent.width; lineHeight: 1.25 }
        Btn { text: qsTr("Copy invite"); symbol: "copy"; kind: "primary"; size: 46; anchors.horizontalCenter: parent.horizontalCenter; onClicked: Session.copyInvite() }
    }
    Typing { id: typing; anchors { left: parent.left; right: parent.right; bottom: quick.top; bottomMargin: 2; leftMargin: 20; rightMargin: 20 } }
    EmojiRow { id: quick; visible: Session.peopleCount > 1; height: visible ? 48 : 0; anchors { left: parent.left; right: parent.right; bottom: composer.top; leftMargin: 10; rightMargin: 10 } }
    WriteLine { on: composer.busy; anchors { left: parent.left; right: parent.right; top: quick.top; leftMargin: Theme.borderWidth; rightMargin: Theme.borderWidth } }
    Composer { id: composer; anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 10; rightMargin: 10; bottomMargin: 8 } }
}
