import QtQuick
import SyncPlay

// Settings row: words on the left, any control on the right.
Item {
    id: root
    property string title
    property string detail
    property bool line: true
    default property alias control: slot.data
    width: parent?.width ?? 400
    height: Math.max(56, words.implicitHeight + 24)
    opacity: enabled ? 1 : .45
    Rectangle { visible: root.line; width: parent.width; height: 1; color: Theme.line }
    Column {
        id: words
        anchors { left: parent.left; right: slot.left; rightMargin: 18; verticalCenter: parent.verticalCenter }
        spacing: 1
        Txt { text: root.title; font.weight: Font.DemiBold; width: parent.width; wrapMode: Text.WordWrap }
        Txt { visible: root.detail; text: root.detail; font.pixelSize: 14; color: Theme.ink2; width: parent.width; wrapMode: Text.WordWrap }
    }
    Row { id: slot; spacing: 10; anchors { right: parent.right; verticalCenter: parent.verticalCenter } }
}
