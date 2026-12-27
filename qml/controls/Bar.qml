import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Thin scroll bar that fades away, or stays faintly visible where a cut-off page could look complete.
ScrollBar {
    id: root
    property bool stays: false
    padding: 3
    minimumSize: .08
    contentItem: Rectangle {
        implicitWidth: root.hovered || root.pressed ? 7 : 5; radius: 4
        color: Theme.ink
        opacity: root.pressed ? .5 : root.active || root.hovered ? .28 : root.stays && root.size < 1 ? .16 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms(200) } }
    }
    background: null
}
