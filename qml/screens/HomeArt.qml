import QtQuick
import SyncPlay

// The big picture on Home: a frame of the film you stopped in, or folds of cloth in the theme's colours.
Item {
    id: root
    readonly property Item provider: picture
    readonly property var latest: Library.latest
    Item {
        id: picture
        anchors.fill: parent
        layer.enabled: true; layer.smooth: true
        ShaderEffect {
            anchors.fill: parent
            visible: art.opacity < 1
            property size size: Qt.size(Math.max(1, width), Math.max(1, height))
            property color deep: Theme.art[0]
            property color mid: Theme.art[1]
            property color light: Theme.art[2]
            fragmentShader: "qrc:/qml/shaders/home.frag.qsb"
        }
        Image {
            id: art
            anchors.fill: parent
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
            cache: false
            source: root.latest.backdrop || root.latest.poster || ""
            opacity: status === Image.Ready ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.ms(420) } }
        }
    }
}
