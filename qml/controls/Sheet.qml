import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// A card in the middle of the window. Esc or a click beside it closes it.
Popup {
    id: root
    property string title
    property real cardWidth: 600
    default property alias body: holder.data
    property bool closable: true
    parent: Overlay.overlay
    modal: true; dim: true; focus: true
    x: Math.round((parent.width - width) / 2); y: Math.round(Math.max(64, (parent.height - height) / 2.2))
    width: Math.min(cardWidth, parent.width - 32)
    height: Math.min(implicitHeight, parent.height - 88)
    padding: 0
    closePolicy: closable ? Popup.CloseOnEscape | Popup.CloseOnPressOutside : Popup.NoAutoClose
    enter: Transition { ParallelAnimation {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms(170) }
        NumberAnimation { property: "scale"; from: .96; to: 1; duration: Theme.ms(220); easing.type: Easing.OutCubic } } }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms(120) } }
    Overlay.modal: Rectangle { color: Theme.dark ? "#66040c12" : "#55201d18"; Behavior on opacity { NumberAnimation { duration: Theme.ms(170) } } }
    background: Glass { radius: Math.min(28, Theme.radius + 6); strength: Math.max(.7, Theme.panelAlpha); MouseArea { anchors.fill: parent } }
    contentItem: Item {
        implicitHeight: flick.y + holder.implicitHeight + 32
        Item {
            id: head
            x: 36; y: 28; width: parent.width - 60; height: root.title ? Math.max(44, name.implicitHeight) : 0; visible: root.title
            Txt { id: name; text: root.title; wrapMode: Text.Wrap; maximumLineCount: 3; font.pixelSize: 28; font.family: Theme.display; font.weight: Theme.displayWeight; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 50 }
            IconBtn { visible: root.closable; anchors { right: parent.right; verticalCenter: parent.verticalCenter } name: "close"; iconSize: 17; label: qsTr("Close"); onClicked: root.close() }
        }
        Flickable {
            id: flick
            x: 36; y: head.y + head.height + (root.title ? 14 : 4)
            width: parent.width - 72; height: parent.height - y - 30
            contentHeight: holder.implicitHeight; contentWidth: width
            clip: contentHeight > height + 1; boundsBehavior: Flickable.StopAtBounds; interactive: contentHeight > height
            ScrollBar.vertical: Bar { stays: true; parent: flick.parent; x: flick.x + flick.width + 12; y: flick.y; height: flick.height }
            Column { id: holder; width: flick.width; spacing: 0 }
        }
    }
}
