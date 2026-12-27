import QtQuick
import SyncPlay

Item {
    id: root
    property var row
    property string msgId
    property color ink: Theme.chatInk
    readonly property string state_: row.fileState ?? ""
    implicitHeight: col.height
    Column {
        id: col
        width: parent.width; spacing: 10
        Row {
            spacing: 12; width: parent.width
            Rectangle { width: 42; height: 42; radius: 11; color: Qt.rgba(root.ink.r, root.ink.g, root.ink.b, .12)
                        Icon { anchors.centerIn: parent; name: root.state_ === "done" ? "check" : "file"; color: root.ink } }
            Column {
                width: parent.width - 54; anchors.verticalCenter: parent.verticalCenter
                Txt { width: parent.width; text: root.row.fileName ?? ""; elide: Text.ElideMiddle; font.weight: Font.DemiBold; font.pixelSize: 15; color: root.ink }
                Txt { width: parent.width; font.pixelSize: 13; color: root.ink; opacity: .75
                      text: App.fileSize(root.row.fileSize ?? 0) + (root.state_ === "moving" ? "  ·  " + Math.round((root.row.progress ?? 0) * 100) + "%"
                            : root.state_ === "waiting" ? "  ·  " + qsTr("waiting for an answer") : root.state_ === "failed" ? "  ·  " + qsTr("did not arrive") : root.state_ === "declined" ? "  ·  " + qsTr("declined") : "") }
            }
        }
        Rectangle { visible: root.state_ === "moving"; width: parent.width; height: 4; radius: 2; color: Qt.rgba(root.ink.r, root.ink.g, root.ink.b, .2)
                    Rectangle { height: 4; radius: 2; color: root.ink; width: parent.width * (root.row.progress ?? 0) } }
        Row {
            visible: ["offered", "failed", "done"].includes(root.state_)
            spacing: 8
            Btn { visible: root.state_ === "offered"; size: 36; kind: "primary"; text: qsTr("Download"); onClicked: Session.chat.acceptFile(root.msgId) }
            Btn { visible: root.state_ === "offered"; size: 36; text: qsTr("No thanks"); onClicked: Session.chat.declineFile(root.msgId) }
            Btn { visible: root.state_ === "failed"; size: 36; text: qsTr("Try again"); onClicked: Session.chat.retryFile(root.msgId) }
            Btn { visible: root.state_ === "done" && !(root.row.isSelf ?? false); size: 36; text: qsTr("Show in folder"); onClicked: Session.chat.showFile(root.msgId) }
        }
    }
}
