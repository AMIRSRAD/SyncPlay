import QtQuick
import SyncPlay

Rectangle {
    id: root
    property string initial
    property real size: 34
    property bool speaking: false
    property bool dim: false
    width: size; height: size; radius: size / 2
    opacity: dim ? .5 : 1
    Rectangle {                          // speaking ring
        anchors.fill: parent; anchors.margins: -4
        radius: width / 2; color: "transparent"
        border.width: 2; border.color: Theme.accentInk
        opacity: root.speaking ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms(140) } }
    }
    Txt { anchors.centerIn: parent; text: root.initial; color: "#07161d"; font.weight: Font.Bold; font.pixelSize: Math.round(root.size * .42) }
}
