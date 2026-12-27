import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// A round-cornered 44 px icon button. `label` is read by screen readers and shown as a tip.
AbstractButton {
    id: root
    property string name
    property string label
    property string keys                 // shown in the tip: "F11"
    property real size: 44
    property real iconSize: 20
    property color ink: Theme.ink
    property color fill: "transparent"
    property color fillHover: Theme.hover
    property real radius: Theme.radiusM - 2
    property bool active: false          // switched on: tinted
    property int badge: 0
    property bool weightBoost: false     // heavier strokes for dot icons
    property string mark                 // tiny text inside the icon: "10"

    implicitWidth: size; implicitHeight: size
    focusPolicy: Qt.TabFocus
    hoverEnabled: true
    Accessible.name: label
    opacity: enabled ? 1 : .38

    contentItem: Item {
        Icon {
            anchors.centerIn: parent
            name: root.name; size: root.iconSize; weight: root.weightBoost ? 2.8 : 1.7
            color: root.active ? Theme.accentInk : root.ink
            scale: root.down ? .86 : 1
            Behavior on scale { NumberAnimation { duration: Theme.ms(90) } }
        }
        Txt { visible: root.mark; anchors.centerIn: parent; anchors.verticalCenterOffset: 1.5; text: root.mark; color: root.ink; font.pixelSize: root.iconSize * .38; font.weight: Font.Bold }
        Rectangle {
            visible: root.badge > 0
            x: parent.width / 2 + 3; y: parent.height / 2 - 17
            width: Math.max(18, number.implicitWidth + 9); height: 18; radius: 9
            color: Theme.accent
            Txt { id: number; anchors.centerIn: parent; text: root.badge > 9 ? "9+" : root.badge
                  color: Theme.accentText; font.pixelSize: 11; font.weight: Font.Bold }
        }
    }
    background: Rectangle {
        radius: root.radius
        color: root.hovered || root.down ? root.fillHover : root.fill
        Behavior on color { ColorAnimation { duration: Theme.ms(110) } }
        Focus { shown: root.visualFocus; radius: root.radius }
    }
    Tip { text: root.label; keys: root.keys; shown: root.hovered && !root.down && root.label }
}
