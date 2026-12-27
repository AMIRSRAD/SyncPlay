import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Plain slider for volume and settings.
Slider {
    id: root
    property color on: Theme.trackOn
    property color off: Theme.track
    property real resetTo: NaN           // double-click goes back to this value
    property string label
    property bool quiet: false           // the knob shows only while it is used
    implicitWidth: 180; implicitHeight: 36
    padding: 0
    focusPolicy: Qt.TabFocus
    Accessible.name: label
    background: Item {
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width; height: 5; radius: 3; color: root.off
            readonly property real zero: root.from < 0 && root.to > 0 ? -root.from / (root.to - root.from) : 0
            Rectangle {
                x: Math.min(parent.zero, root.visualPosition) * parent.width
                width: Math.abs(root.visualPosition - parent.zero) * parent.width
                height: 5; radius: 3; color: root.on
            }
        }
    }
    handle: Rectangle {
        x: root.visualPosition * (root.width - width); y: (root.height - height) / 2
        width: 16; height: 16; radius: 8
        color: Theme.t.play === "" && !Theme.dark ? Theme.trackOn : "#ffffff"
        border.width: !Theme.dark ? 3 : 0; border.color: Theme.borderWidth > 2 ? Theme.border : "#ffffff"
        opacity: !root.quiet || root.hovered || root.pressed || root.visualFocus ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms(110) } }
        scale: root.pressed ? 1.2 : root.hovered ? 1.08 : 1
        Behavior on scale { NumberAnimation { duration: Theme.ms(100) } }
        Focus { shown: root.visualFocus; radius: 11 }
    }
    HoverHandler { cursorShape: Qt.PointingHandCursor }
    // Later, because the slider still handles the end of this click itself.
    TapHandler { onDoubleTapped: if (!isNaN(root.resetTo)) Qt.callLater(() => { home.when = true; root.moved(); home.when = false }) }
    // A plain assignment would cut the slider off from its setting.
    Binding { id: home; target: root; property: "value"; value: root.resetTo; when: false; restoreMode: Binding.RestoreBinding }
}
