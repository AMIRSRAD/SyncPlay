import QtQuick
import SyncPlay
import QtQuick.Window

// A floating panel. Glass over the film in the glass theme, a solid card in the others.
Item {
    id: root
    property color tint: Theme.panel
    property real strength: Theme.panelAlpha
    property real radius: Theme.radius
    property color border: Theme.border
    property real borderWidth: Theme.borderWidth
    property real shadow: Theme.shadow
    property real shine: Theme.shine
    property bool blur: Theme.blur

    ShaderEffect {
        anchors.fill: parent
        anchors.margins: -pad
        readonly property Main win: root.Window.window as Main
        readonly property real dpr: root.Window.window?.screen?.devicePixelRatio ?? 1
        property var source: root.blur && win ? win.backdrop : win?.blank ?? null
        property real pad: root.shadow > 0 ? Math.min(44, 14 + Math.min(root.width, root.height) * .16) : 2
        property real radius: root.radius
        property real borderWidth: root.borderWidth
        property color tint: Qt.rgba(root.tint.r, root.tint.g, root.tint.b, root.blur ? root.strength : root.tint.a)
        property color border: root.border
        property vector4d stage: win ? Qt.vector4d(win.stageRect.x * dpr, win.stageRect.y * dpr,
                                                   Math.max(1, win.stageRect.width * dpr), Math.max(1, win.stageRect.height * dpr))
                                     : Qt.vector4d(0, 0, 1, 1)
        property size box: Qt.size(root.width, root.height)
        property real shine: root.shine
        property real shadow: root.shadow
        property real blurOn: root.blur && win ? 1 : 0
        property real px: 1 / dpr
        fragmentShader: "qrc:/qml/shaders/glass.frag.qsb"
        blending: true
    }
}
