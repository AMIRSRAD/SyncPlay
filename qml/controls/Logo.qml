import QtQuick
import SyncPlay
import QtQuick.Shapes

Item {
    id: root
    property real size: 28
    implicitWidth: size * 22 / 28; implicitHeight: size
    Shape {
        width: 22; height: 28; scale: root.size / 28; anchors.centerIn: parent
        preferredRendererType: Shape.CurveRenderer
        ShapePath { strokeColor: "#6fe0ea"; strokeWidth: 3.5; capStyle: ShapePath.RoundCap; fillColor: "transparent"
            PathSvg { path: "M18 1C17 7 4 7 4 14a4 4 0 0 0 7 2.5" } }
        ShapePath { strokeColor: "#4d93f5"; strokeWidth: 3.5; capStyle: ShapePath.RoundCap; fillColor: "transparent"
            PathSvg { path: "M4 27c1-6 14-6 14-13a4 4 0 0 0-7-2.5" } }
    }
}
