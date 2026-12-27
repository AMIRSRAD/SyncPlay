import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

MenuItem {
    id: root
    property string symbol: subMenu?.icon.name ?? ""
    property string keys
    property bool danger: false
    implicitHeight: 40
    implicitWidth: label.implicitWidth + 44 + (keys ? keysText.implicitWidth + 28 : 18) + (subMenu ? 26 : 0)
    opacity: enabled ? 1 : .4
    leftPadding: 0; rightPadding: 0
    indicator: null
    arrow: Icon { visible: root.subMenu; name: "forward"; size: 14; color: Theme.ink2; x: root.width - 24; anchors.verticalCenter: parent?.verticalCenter }
    contentItem: Item {
        Icon { x: 12; anchors.verticalCenter: parent.verticalCenter; size: 18; name: root.checkable ? (root.checked ? "check" : "") : root.symbol
               color: root.checkable ? Theme.accentInk : root.danger ? Theme.danger : Theme.ink2 }
        Txt { id: label; x: 42; anchors.verticalCenter: parent.verticalCenter; text: root.text; font.pixelSize: 15; color: root.danger ? Theme.danger : Theme.ink
              width: Math.min(implicitWidth, parent.width - 54 - (root.keys ? keysText.implicitWidth + 12 : 0)) }
        Txt { id: keysText; visible: root.keys; anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter } text: root.keys; font.pixelSize: 13; color: Theme.ink3 }
    }
    background: Rectangle { radius: 10; color: root.highlighted ? Theme.hover : "transparent" }
}
