import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Dropdown. options: [{id, text}]
AbstractButton {
    id: root
    property var options: []
    property var current
    signal picked(var id)
    implicitWidth: 230; implicitHeight: 42
    focusPolicy: Qt.TabFocus; hoverEnabled: true
    readonly property var chosen: options.find(o => o.id === current)
    Accessible.role: Accessible.ComboBox; Accessible.name: chosen?.text ?? ""
    onClicked: menu.opened ? menu.close() : menu.open()
    contentItem: Item {
        Txt { anchors { left: parent.left; leftMargin: 14; right: arrow.left; rightMargin: 6; verticalCenter: parent.verticalCenter } text: root.chosen?.text ?? ""; font.pixelSize: 15 }
        Icon { id: arrow; name: "down"; size: 14; color: Theme.ink2; anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter } }
    }
    background: Rectangle { radius: Theme.radiusM - 2; color: root.hovered ? Theme.fillHover : Theme.fill; border.width: Theme.borderWidth > 2 ? 3 : 0; border.color: Theme.border
                            Focus { shown: root.visualFocus; radius: parent.radius + 3 } }
    Popup {
        id: menu
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        y: root.height + 6; width: Math.max(root.width, 200); padding: 7; margins: 12
        height: Math.min(list.contentHeight + 14, 330)
        background: Glass { radius: 16; strength: Math.max(.88, Theme.panelAlpha) }
        contentItem: ListView {
            id: list
            clip: true; model: root.options; boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: Bar {}
            delegate: ItemDelegate {
                id: row
                required property var modelData
                width: ListView.view.width; height: 38
                onClicked: { menu.close(); root.picked(modelData.id) }
                contentItem: Item {
                    Icon { x: 2; name: "check"; size: 16; visible: row.modelData.id === root.current; color: Theme.accentInk; anchors.verticalCenter: parent.verticalCenter }
                    Txt { x: 26; width: parent.width - 30; text: row.modelData.text; font.pixelSize: 15; anchors.verticalCenter: parent.verticalCenter }
                }
                background: Rectangle { radius: 10; color: row.hovered || row.visualFocus ? Theme.hover : "transparent" }
            }
        }
    }
}
