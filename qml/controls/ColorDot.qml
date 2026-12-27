import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// "Any other colour": a round button that opens a small colour board.
AbstractButton {
    id: root
    property color current: "white"
    property bool on: false              // the present colour is one of our own making
    signal picked(color c)
    width: 30; height: 30; focusPolicy: Qt.TabFocus; hoverEnabled: true
    Accessible.name: qsTr("Another colour")
    onClicked: { if (board.opened) return board.close(); board.take(current); board.open() }
    contentItem: null
    background: Rectangle {
        radius: 15; color: root.on ? root.current : "transparent"
        border.width: root.on ? 3 : 0; border.color: Theme.ink
        Rectangle {
            visible: !root.on; anchors.fill: parent; radius: 15; rotation: 20
            gradient: Gradient { orientation: Gradient.Horizontal
                GradientStop { position: 0; color: "#ff6b6b" } GradientStop { position: .33; color: "#ffd23f" } GradientStop { position: .66; color: "#4fd1a5" } GradientStop { position: 1; color: "#7a7bff" } }
        }
        Focus { shown: root.visualFocus; radius: 18 }
    }
    Tip { shown: root.hovered && !board.opened; text: root.Accessible.name }

    Popup {
        id: board
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        property real h: 0; property real s: 0; property real v: 1
        readonly property color shade: Qt.hsva(h, s, v, 1)
        function take(c) { h = Math.max(0, c.hsvHue); s = c.hsvSaturation; v = c.hsvValue }
        function tell() { root.picked(shade); hex.text = String(shade) }
        onOpened: hex.text = String(shade)
        y: root.height + 10; x: root.width - width; width: 268; padding: 14; margins: 12; focus: true
        background: Glass { radius: 18; strength: Math.max(.9, Theme.panelAlpha) }
        contentItem: Column {
            spacing: 12
            Rectangle {                  // left to right: stronger; bottom to top: brighter
                width: parent.width; height: 150; radius: 10; color: Qt.hsva(board.h, 1, 1, 1)
                Rectangle { anchors.fill: parent; radius: 10; gradient: Gradient { orientation: Gradient.Horizontal; GradientStop { position: 0; color: "#ffffffff" } GradientStop { position: 1; color: "#00ffffff" } } }
                Rectangle { anchors.fill: parent; radius: 10; gradient: Gradient { GradientStop { position: 0; color: "#00000000" } GradientStop { position: 1; color: "#ff000000" } } }
                Rectangle { x: board.s * parent.width - 9; y: (1 - board.v) * parent.height - 9; width: 18; height: 18; radius: 9; color: board.shade; border { width: 2; color: "white" } }
                MouseArea {
                    anchors.fill: parent; preventStealing: true
                    function go(m) { board.s = Math.max(0, Math.min(1, m.x / width)); board.v = 1 - Math.max(0, Math.min(1, m.y / height)); board.tell() }
                    onPressed: m => go(m); onPositionChanged: m => go(m)
                }
            }
            Rectangle {
                width: parent.width; height: 16; radius: 8
                gradient: Gradient { orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: "#ff0000" } GradientStop { position: .167; color: "#ffff00" } GradientStop { position: .333; color: "#00ff00" } GradientStop { position: .5; color: "#00ffff" }
                    GradientStop { position: .667; color: "#0000ff" } GradientStop { position: .833; color: "#ff00ff" } GradientStop { position: 1; color: "#ff0000" } }
                Rectangle { x: board.h * parent.width - 9; y: -1; width: 18; height: 18; radius: 9; color: Qt.hsva(board.h, 1, 1, 1); border { width: 2; color: "white" } }
                MouseArea {
                    anchors { fill: parent; margins: -5 } preventStealing: true
                    function go(m) { board.h = Math.max(0, Math.min(.999, (m.x - 5) / parent.width)); if (board.s < .05) board.s = .7; if (board.v < .1) board.v = .9; board.tell() }
                    onPressed: m => go(m); onPositionChanged: m => go(m)
                }
            }
            Field { id: hex; size: 15; input.height: 40; input.maximumLength: 7; input.Accessible.name: qsTr("Colour code")
                    onEdited: { const t = text.trim().replace(/^#?/, "#"); if (/^#[0-9a-f]{6}$/i.test(t)) { board.take(Qt.color(t)); root.picked(t) } } }
        }
    }
}
