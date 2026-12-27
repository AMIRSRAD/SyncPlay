import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Who is here and whether everyone is in step.
AbstractButton {
    id: root
    focusPolicy: Qt.TabFocus
    hoverEnabled: true
    implicitHeight: 42
    implicitWidth: row.implicitWidth + 26
    Accessible.name: Session.statusText
    contentItem: Item {
        Row {
            id: row
            anchors.verticalCenter: parent.verticalCenter
            x: 8; spacing: 10
            Row {
                spacing: -8
                anchors.verticalCenter: parent.verticalCenter
                Repeater {
                    model: Session.peers
                    Avatar {
                        required property int index
                        required property bool isSelf
                        required initial
                        required speaking
                        required property bool away
                        required color
                        visible: !isSelf && index < 5
                        size: 28; dim: away
                    }
                }
            }
            Rectangle {
                visible: Session.peopleCount < 2 || Session.syncState !== "synced"
                anchors.verticalCenter: parent.verticalCenter
                width: 8; height: 8; radius: 4
                color: Session.state === "reconnecting" ? Theme.danger : Session.syncState === "synced" ? Theme.good : Theme.warn
            }
            Txt { text: Session.statusText; font.pixelSize: 15; font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
        }
    }
    background: Glass {
        radius: Theme.radiusM; shadow: 0
        tint: Theme.framed ? Theme.fill : Theme.panel
        strength: root.hovered ? Theme.panelAlpha * .8 : Theme.panelAlpha
        Focus { shown: root.visualFocus; radius: Theme.radiusM + 3 }
    }
    Tip { shown: root.hovered; text: Session.via ? Session.via + (Session.encrypted ? qsTr(", encrypted") : "") : qsTr("Open the room") }
}
