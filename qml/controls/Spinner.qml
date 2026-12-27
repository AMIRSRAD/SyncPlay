import QtQuick
import SyncPlay
import QtQuick.Shapes

Item {
    id: root
    property real size: 24
    property color color: Theme.ink
    property real thick: Math.max(2, size / 11)
    implicitWidth: size; implicitHeight: size
    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: root.color; strokeWidth: root.thick; fillColor: "transparent"; capStyle: ShapePath.RoundCap
            PathAngleArc { centerX: root.size / 2; centerY: root.size / 2; radiusX: (root.size - root.thick) / 2; radiusY: radiusX; startAngle: 0; sweepAngle: 260 }
        }
        // Steps at 30 a second: an Animator would redraw the window at the full rate of the screen.
        Timer { interval: Settings.reduceMotion ? 250 : 33; repeat: true; running: root.visible; onTriggered: parent.rotation = (parent.rotation + (Settings.reduceMotion ? 45 : 13)) % 360 }
    }
}
