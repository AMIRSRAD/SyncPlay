import QtQuick
import SyncPlay

Item {
    id: root
    readonly property var who: Session.chat.typing
    readonly property bool on: who.length > 0
    property color ink: Theme.chatInk2
    height: 26
    property int beat: 1                 // which dot is lit; stepped, so typing costs 3 redraws a second
    Timer { interval: 300; repeat: true; running: root.on && root.visible && !Settings.reduceMotion; onTriggered: root.beat = (root.beat + 1) % 4 }
    implicitWidth: line.implicitWidth
    Row {
        id: line
        spacing: 8; anchors.verticalCenter: parent.verticalCenter
        opacity: root.on ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms(160) } }
        Row {
            spacing: 4; anchors.verticalCenter: parent.verticalCenter
            Repeater { model: 3
                Rectangle {
                    id: dot
                    required property int index
                    width: 5; height: 5; radius: 3; color: root.ink
                    opacity: Math.abs(root.beat - index) < .5 ? 1 : .35
                } }
        }
        Txt { font.pixelSize: 14; color: root.ink
              text: root.who.length === 1 ? qsTr("%1 is typing").arg(root.who[0]) : root.who.length > 1 ? qsTr("Several people are typing") : "" }
    }
}
