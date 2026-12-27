import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// kind: "primary" | "secondary" | "quiet" | "danger"
AbstractButton {
    id: root
    property string kind: "secondary"
    property string symbol
    property real size: 52
    property color ink: kind === "primary" ? Theme.accentText : kind === "danger" ? Theme.danger : Theme.ink
    property bool busy: false

    implicitHeight: size
    implicitWidth: Math.ceil(row.implicitWidth) + (size >= 50 ? 48 : size >= 42 ? 36 : 26)
    focusPolicy: Qt.TabFocus
    hoverEnabled: true
    opacity: enabled ? 1 : .45
    Accessible.name: text

    contentItem: Item {
        Row {
            id: row
            anchors.centerIn: parent
            spacing: 10
            scale: root.down ? .97 : 1
            Behavior on scale { NumberAnimation { duration: Theme.ms(90) } }
            Icon { visible: root.symbol && !root.busy; name: root.symbol; size: root.size >= 50 ? 20 : 18; color: root.ink
                   anchors.verticalCenter: parent.verticalCenter }
            Spinner { visible: root.busy; size: 18; color: root.ink; anchors.verticalCenter: parent.verticalCenter }
            Txt { visible: root.text; text: root.text; color: root.ink; font.pixelSize: root.size >= 42 ? 16 : 14; font.weight: Font.Bold
                  anchors.verticalCenter: parent.verticalCenter }
        }
    }
    background: Rectangle {
        radius: Math.min(Theme.radiusM, height / 2)
        readonly property color base: root.kind === "primary" ? Theme.accent : root.kind === "quiet" ? "transparent" : Theme.fill
        color: root.hovered || root.down
               ? root.kind === "primary" ? Qt.lighter(Theme.accent, Theme.dark ? 1.1 : 1.14) : root.kind === "quiet" ? Theme.hover : Theme.fillHover
               : base
        border.width: Theme.borderWidth > 2 && root.kind !== "quiet" ? 3 : 0
        border.color: Theme.border
        Behavior on color { ColorAnimation { duration: Theme.ms(110) } }
        Focus { shown: root.visualFocus; radius: parent.radius + 3 }
    }
}
