import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

ToolTip {
    id: root
    property bool shown
    property string keys
    visible: shown
    delay: 550
    y: -height - 8
    margins: 10
    padding: 0
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms(120) } }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms(80) } }
    contentItem: Row {
        padding: 8; leftPadding: 12; rightPadding: 12; spacing: 8
        Txt { text: root.text; font.pixelSize: 14; font.weight: Font.Medium }
        Txt { visible: root.keys; text: root.keys; font.pixelSize: 13; color: Theme.ink3 }
    }
    background: Glass { radius: 10; tint: Theme.panel; strength: .86; shadow: 0 }
}
