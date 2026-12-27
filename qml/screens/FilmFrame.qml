import QtQuick
import SyncPlay
import QtQuick.Window

ShaderEffect {
    id: root
    property Item target
    x: target.x - pad; y: target.y - pad; width: target.width + 2 * pad; height: target.height + 2 * pad
    property real pad: Theme.frameWidth + 48
    property real radius: Theme.frameWidth > 0 ? Math.max(6, Theme.radius - 6) : Theme.radius
    property real ring: Theme.frameWidth
    property real shadow: Theme.shadow * .9
    property real px: 1 / (Window.window?.screen?.devicePixelRatio ?? 1)
    property size box: Qt.size(target.width, target.height)
    // The window's colour behind the frame's upper and lower edge (it runs from bg to bg2).
    readonly property real tall: Window.window?.height ?? 1
    function behind(y) { const t = Math.max(0, Math.min(1, y / tall)), a = Theme.bg, b = Theme.bg2
        return Qt.rgba(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, 1) }
    property color corner: behind(target.y)
    property color cornerLow: behind(target.y + target.height)
    property color ringColor: Theme.frame
    fragmentShader: "qrc:/qml/shaders/frame.frag.qsb"
}
