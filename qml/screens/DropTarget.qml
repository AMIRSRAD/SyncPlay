import QtQuick
import SyncPlay
import QtQuick.Window

DropArea {
    id: root
    readonly property Main win: Window.window as Main
    readonly property bool chatSide: win.sideChat && containsDrag && drag.x > width - win.chatWidth - 30
    keys: ["text/uri-list", "text/plain"]
    onDropped: d => {
        if (d.hasUrls) App.dropped(d.urls, chatSide)
        else if (d.hasText) Control.open(d.text.trim())
        d.accept(Qt.CopyAction)
    }
    Rectangle { anchors.fill: parent; visible: root.containsDrag; color: "#8c040c12"
        Glass {
            x: root.chatSide ? parent.width - root.win.chatWidth - 20 : (parent.width - (root.win.sideChat ? root.win.chatWidth : 0) - width) / 2
            y: root.chatSide ? 76 : (parent.height - height) / 2
            width: root.chatSide ? root.win.chatWidth : 420; height: root.chatSide ? parent.height - 96 : 170
            borderWidth: 2; border: Theme.accentInk
            Column { anchors.centerIn: parent; spacing: 12
                Icon { name: root.chatSide ? "send" : "play"; size: 34; color: Theme.accentInk; anchors.horizontalCenter: parent.horizontalCenter }
                Txt { text: root.chatSide ? qsTr("Drop to send") : qsTr("Drop to play"); font.pixelSize: 20; font.weight: Font.Bold; anchors.horizontalCenter: parent.horizontalCenter }
                Txt { visible: !root.chatSide; text: qsTr("Several files play one after another. Subtitles are added."); font.pixelSize: 14; color: Theme.ink2; anchors.horizontalCenter: parent.horizontalCenter } }
        }
    }
}
