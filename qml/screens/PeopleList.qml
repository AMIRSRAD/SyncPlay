import QtQuick
import SyncPlay

Column {
    Repeater {
        model: Session.peers
        Item {
            id: row
            required property int peerId
            required property string name
            required property string initial
            required property bool isSelf
            required property bool isHost
            required property bool speaking
            required property bool inCall
            required property bool micMuted
            required property bool away
            required property string note
            required property int ping
            required property color color
            width: parent.width; height: 46
            HoverHandler { id: hover }
            Avatar { id: av; size: 34; initial: row.initial; color: row.color; speaking: row.speaking; dim: row.away; anchors.verticalCenter: parent.verticalCenter }
            Txt { anchors { left: av.right; leftMargin: 14; verticalCenter: parent.verticalCenter } text: row.isSelf ? qsTr("%1 (you)").arg(row.name) : row.name; font.weight: Font.Medium; width: Math.min(implicitWidth, parent.width - 250) }
            Row {
                anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                spacing: 10
                Icon { visible: row.inCall; name: row.micMuted ? "micOff" : "mic"; size: 16; color: Theme.ink2; anchors.verticalCenter: parent.verticalCenter }
                Txt { text: row.note + (row.ping >= 0 && hover.hovered ? "  ·  " + row.ping + " ms" : ""); font.pixelSize: 15; color: Theme.ink2; anchors.verticalCenter: parent.verticalCenter }
                IconBtn { visible: Session.isHost && !row.isSelf && hover.hovered; size: 34; iconSize: 14; name: "close"; label: qsTr("Remove from the room"); onClicked: Session.removePeer(row.peerId) }
            }
        }
    }
}
