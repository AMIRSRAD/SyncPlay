import QtQuick
import SyncPlay

// Keyboard focus ring.
Rectangle {
    property bool shown
    anchors.fill: parent
    anchors.margins: -3
    visible: shown
    color: "transparent"
    border.width: 2
    border.color: Theme.accentInk
}
