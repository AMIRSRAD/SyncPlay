import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

Popup {
    id: root
    parent: Overlay.overlay
    width: 440; height: Math.min(560, parent.height - 170, Math.max(230, list.contentHeight + 84)); padding: 0; margins: 16; focus: true
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms(140) } }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms(100) } }
    background: Glass { strength: Math.max(.8, Theme.panelAlpha); MouseArea { anchors.fill: parent } }
    property real gone: 0                // see TracksMenu
    onAboutToHide: gone = Date.now()
    function openFor(item) { if (Date.now() - gone < 250) return; const p = item.mapToItem(Overlay.overlay, item.width / 2, 0); x = Math.max(16, p.x - width / 2); const bar = item.Window.window.controls; y = Qt.binding(() => Math.max(70, bar.y - height - 10)); open() }
    function openCentred() { x = (parent.width - width) / 2; y = (parent.height - height) / 2; open() }
    contentItem: Item {
        Txt { x: 22; y: 18; text: qsTr("Up next"); font.pixelSize: 19; font.weight: Font.Bold }
        Row { anchors { right: parent.right; rightMargin: 12; top: parent.top; topMargin: 10 }
            IconBtn { name: "shuffle"; label: qsTr("Mix the order"); enabled: Player.playlist.length > 2; onClicked: Player.playlistShuffle() }
            IconBtn { name: Settings.repeatMode === "one" ? "repeatOne" : "repeat"; active: Settings.repeatMode !== "off"
                      label: ({ off: qsTr("Repeat: off"), one: qsTr("Repeat: this film"), all: qsTr("Repeat: the whole list") })[Settings.repeatMode]
                      onClicked: Settings.repeatMode = ({ off: "all", all: "one", one: "off" })[Settings.repeatMode] }
            IconBtn { name: "trash"; label: qsTr("Empty the list"); enabled: Player.playlist.length > 1; onClicked: Player.clearPlaylist() }
            IconBtn { name: "plus"; label: qsTr("Add files"); onClicked: App.pickMedia(true) } }
        ListView {
            id: list
            anchors { fill: parent; topMargin: 66; bottomMargin: 12; leftMargin: 10; rightMargin: 10 }
            clip: true; model: Player.playlist; boundsBehavior: Flickable.StopAtBounds; spacing: 2
            ScrollBar.vertical: Bar {}
            property int dragFrom: -1
            property int dragTo: -1
            delegate: ItemDelegate {
                id: row
                required property var modelData
                required property int index
                width: list.width; height: 48
                Accessible.role: Accessible.ListItem; Accessible.name: modelData.title; Accessible.selected: modelData.current
                onClicked: if (!modelData.current) Player.playlistPlay(index)
                Keys.onReturnPressed: Player.playlistPlay(index)
                background: Rectangle { radius: 12; color: row.modelData.current ? Theme.fill : row.hovered ? Theme.hover : "transparent"
                    Rectangle { visible: list.dragTo === row.index && list.dragFrom !== row.index; width: parent.width; height: 2; color: Theme.accentInk; y: list.dragFrom < row.index ? parent.height : -1 } }
                contentItem: Item {
                    Icon { visible: row.modelData.current; x: 4; name: "play"; size: 15; color: Theme.accentInk; anchors.verticalCenter: parent.verticalCenter }
                    Txt { visible: !row.modelData.current; x: 4; width: 18; text: row.index + 1; font.pixelSize: 13; color: Theme.ink3; anchors.verticalCenter: parent.verticalCenter }
                    Txt { x: 32; width: parent.width - 32 - (row.hovered ? 38 : 0); text: row.modelData.title; elide: Text.ElideMiddle; font.pixelSize: 15; font.weight: row.modelData.current ? Font.DemiBold : Font.Normal; anchors.verticalCenter: parent.verticalCenter }
                    Row { visible: row.hovered; anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        IconBtn { size: 34; iconSize: 14; name: "close"; label: qsTr("Remove"); onClicked: Player.playlistRemove(row.index) } }
                }
                DragHandler { target: null; yAxis.enabled: true; xAxis.enabled: false
                    onActiveChanged: { if (active) list.dragFrom = row.index; else { if (list.dragTo >= 0 && list.dragTo !== list.dragFrom) Player.playlistMove(list.dragFrom, list.dragTo); list.dragFrom = list.dragTo = -1 } }
                    onCentroidChanged: if (active) { const i = list.indexAt(10, row.y + centroid.position.y); if (i >= 0) list.dragTo = i } }
            }
        }
        Txt { visible: Player.playlist.length === 0; anchors.centerIn: parent; text: qsTr("Drop files here or press +"); color: Theme.ink2 }
    }
}
