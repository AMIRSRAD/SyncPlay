import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

Column {
    id: root
    signal done
    spacing: 10
    Row { spacing: 8; width: parent.width
        Field { id: words; width: parent.width - 52; placeholder: qsTr("Name of the film"); text: Player.title; onAccepted: SubtitleSearch.search(text) }
        IconBtn { size: 44; name: "search"; label: qsTr("Search"); fill: Theme.fill; fillHover: Theme.fillHover; anchors.verticalCenter: parent.verticalCenter; onClicked: SubtitleSearch.search(words.text) } }
    Item { width: parent.width; height: 220
        Column { anchors.centerIn: parent; spacing: 12; visible: SubtitleSearch.state !== "results"; width: parent.width - 20
            Spinner { visible: ["searching", "downloading"].includes(SubtitleSearch.state); anchors.horizontalCenter: parent.horizontalCenter }
            Txt { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap; font.pixelSize: 15; color: Theme.ink2
                  text: SubtitleSearch.message || (SubtitleSearch.state === "searching" ? qsTr("Searching") : SubtitleSearch.state === "downloading" ? qsTr("Downloading") : "") } }
        ListView {
            anchors.fill: parent; clip: true; visible: SubtitleSearch.state === "results"; model: SubtitleSearch.results; boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: Bar {}
            delegate: ItemDelegate {
                id: hit
                required property var modelData
                width: ListView.view.width; height: 52
                onClicked: SubtitleSearch.download(modelData.id)
                background: Rectangle { radius: 11; color: hit.hovered ? Theme.hover : "transparent" }
                contentItem: Column { leftPadding: 4
                    Txt { width: parent.width - 8; text: hit.modelData.name; font.pixelSize: 14; elide: Text.ElideMiddle }
                    Txt { width: parent.width - 8; font.pixelSize: 13; color: hit.modelData.exact ? Theme.good : Theme.ink2; text: hit.modelData.language + "  ·  " + (hit.modelData.exact ? qsTr("made for this file") : qsTr("%L1 downloads").arg(hit.modelData.downloads)) } }
            }
        }
    }
    Btn { size: 38; kind: "quiet"; symbol: "back"; text: qsTr("Back"); onClicked: root.done() }
}
