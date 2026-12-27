import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

AbstractButton {
    id: root
    property real size: 54
    implicitWidth: size; implicitHeight: size
    focusPolicy: Qt.TabFocus; hoverEnabled: true
    readonly property bool finished: Player.ended
    Accessible.name: Player.playing ? qsTr("Pause") : qsTr("Play")
    onClicked: finished ? (Control.seek(0), Control.play()) : Control.toggle()
    contentItem: Item {
        Row {                            // pause: two bars that never blur
            visible: Player.playing && !root.finished
            anchors.centerIn: parent; spacing: 6
            Rectangle { width: 4.5; height: 18; radius: 2; color: Theme.playInk }
            Rectangle { width: 4.5; height: 18; radius: 2; color: Theme.playInk }
        }
        Icon { visible: !Player.playing || root.finished; anchors.centerIn: parent; anchors.horizontalCenterOffset: root.finished ? 0 : 1
               name: root.finished ? "repeat" : "play"; size: 22; color: Theme.playInk }
    }
    background: Rectangle {
        radius: Theme.radiusS < 6 || Theme.borderWidth > 2 ? Theme.radiusM : width / 2
        color: root.hovered ? Qt.lighter(Theme.play, 1.08) : Theme.play
        border.width: Theme.borderWidth > 2 ? 4 : 0; border.color: Theme.border
        scale: root.down ? .93 : root.hovered ? 1.04 : 1
        Behavior on scale { NumberAnimation { duration: Theme.ms(110) } }
        Focus { shown: root.visualFocus; radius: parent.radius + 3 }
    }
    Tip { shown: root.hovered && !root.down; text: root.Accessible.name; keys: qsTr("Space") }
}
