import QtQuick
import SyncPlay
import QtQuick.Controls.Basic
import QtQuick.Shapes

// Only the sign itself, solid and without a disc; a soft circle appears under the pointer.
AbstractButton {
    id: root
    property real size: 56
    implicitWidth: size; implicitHeight: size
    focusPolicy: Qt.TabFocus; hoverEnabled: true
    readonly property bool finished: Player.ended
    readonly property bool pausing: Player.playing && !finished
    Accessible.name: Player.playing ? qsTr("Pause") : qsTr("Play")
    onClicked: finished ? (Control.seek(0), Control.play()) : Control.toggle()

    component Sign: Item {
        property bool on
        anchors.centerIn: parent; width: 32; height: 32
        opacity: on ? 1 : 0; scale: on ? 1 : .7; visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms(130) } }
        Behavior on scale { NumberAnimation { duration: Theme.ms(170); easing.type: Easing.OutCubic } }
    }
    contentItem: Item {
        scale: root.down ? .9 : 1
        Behavior on scale { NumberAnimation { duration: Theme.ms(100) } }
        Sign {
            on: root.pausing
            Rectangle { x: 6; y: 4; width: 7; height: 24; radius: 1.5; color: Theme.ink; antialiasing: true }
            Rectangle { x: 19; y: 4; width: 7; height: 24; radius: 1.5; color: Theme.ink; antialiasing: true }
        }
        Sign {
            on: !root.pausing && !root.finished
            Shape {
                anchors.fill: parent; preferredRendererType: Shape.CurveRenderer
                ShapePath { fillColor: Theme.ink; strokeColor: Theme.ink; strokeWidth: 2.5; joinStyle: ShapePath.RoundJoin
                    PathSvg { path: "M8.500 5 27 16 8.500 27z" } }
            }
        }
        Sign { on: root.finished; Icon { anchors.centerIn: parent; name: "repeat"; size: 32; weight: 2 } }
    }
    background: Rectangle {
        radius: width / 2
        color: root.hovered || root.down ? Theme.hover : "transparent"
        Behavior on color { ColorAnimation { duration: Theme.ms(110) } }
        Focus { shown: root.visualFocus; radius: parent.radius + 3 }
    }
    Tip { shown: root.hovered && !root.down; text: root.Accessible.name; keys: qsTr("Space") }
}
