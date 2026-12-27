import QtQuick
import SyncPlay

// One emoji. It is a picture, so it grows by its font size; stretching it would make it blocky.
Text {
    property real size: 24
    property real zoom: 1
    font.family: Theme.family; font.pixelSize: Math.round(size * zoom)
    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
    textFormat: Text.PlainText; color: Theme.ink
}
