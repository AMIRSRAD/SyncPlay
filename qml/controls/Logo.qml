import QtQuick

// The S of the app's icon, without its tile.
Image {
    property real size: 28
    height: size; width: size * 113 / 178
    source: "qrc:/qt/qml/SyncPlay/assets/Mark.png"
    mipmap: true
}
