import QtQuick
import SyncPlay

// The big picture on Home: a frame of the film you stopped in, or our own lighthouse.
Item {
    id: root
    readonly property Item provider: picture
    readonly property string own: "qrc:/qt/qml/SyncPlay/qml/art/scene.svg"
    readonly property var latest: Library.latest
    Item {
        id: picture
        anchors.fill: parent
        layer.enabled: true; layer.smooth: true
        Rectangle { anchors.fill: parent; color: "#071017" }
        Image {
            id: art
            anchors.fill: parent
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
            cache: false
            source: root.latest.backdrop || root.latest.poster || root.own
            sourceSize: source.toString().endsWith(".svg") ? Qt.size(Math.ceil(Math.max(width, height * 1.6) / 64) * 64, 0) : undefined
            onStatusChanged: if (status === Image.Error) source = root.own
            opacity: status === Image.Ready ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.ms(420) } }
        }
    }
}
