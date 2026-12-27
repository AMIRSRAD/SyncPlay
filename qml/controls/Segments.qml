import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Pick one of a few. options: [{id, text}]
Rectangle {
    id: root
    property var options: []
    property string current
    property real size: 54
    signal picked(string id)
    width: parent?.width ?? 300; height: size
    radius: Theme.radiusM + 2
    color: Theme.dark ? Theme.framed ? Theme.field : "#66030b10" : Theme.track
    Rectangle {
        readonly property int at: Math.max(0, root.options.findIndex(o => o.id === root.current))
        width: (root.width - 8) / Math.max(1, root.options.length); height: root.height - 8; y: 4
        x: 4 + at * width
        radius: Theme.radiusM - 1
        color: Theme.dark ? Theme.fillHover : "#ffffff"
        border.width: Theme.borderWidth > 2 ? 3 : 0; border.color: Theme.border
        Behavior on x { NumberAnimation { duration: Theme.ms(180); easing.type: Easing.OutCubic } }
    }
    Row {
        anchors { fill: parent; margins: 4 }
        Repeater {
            model: root.options
            AbstractButton {
                id: b
                required property var modelData
                width: (root.width - 8) / root.options.length; height: root.height - 8
                focusPolicy: Qt.TabFocus; hoverEnabled: true
                Accessible.role: Accessible.RadioButton; Accessible.name: modelData.text; Accessible.checked: root.current === modelData.id
                onClicked: root.picked(modelData.id)
                contentItem: Txt { text: b.modelData.text; horizontalAlignment: Text.AlignHCenter; font.weight: Font.Bold; font.pixelSize: root.size > 46 ? 16 : 14
                                   color: root.current === b.modelData.id || b.hovered ? Theme.ink : Theme.ink2 }
                background: Item { Focus { shown: b.visualFocus; radius: Theme.radiusM } }
            }
        }
    }
}
