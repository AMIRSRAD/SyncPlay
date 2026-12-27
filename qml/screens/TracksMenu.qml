import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Subtitles on the left, sound on the right.
Popup {
    id: root
    property bool finding: false
    property string part                 // "subtitles", "sound", or both
    // What is left for a list between its heading, the timing and the buttons.
    readonly property real listMax: Math.max(84, Math.min(260, parent.height - 336))
    property Item controls
    parent: Overlay.overlay
    padding: 0; margins: 16; focus: true
    width: part ? 360 : 620; height: Math.min(parent.height - 160, content.implicitHeight + 44)
    enter: Transition { ParallelAnimation { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms(140) } NumberAnimation { property: "scale"; from: .97; to: 1; duration: Theme.ms(160); easing.type: Easing.OutCubic } } }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms(100) } }
    transformOrigin: Popup.Bottom
    background: Glass { strength: Math.max(.8, Theme.panelAlpha); MouseArea { anchors.fill: parent } }
    onClosed: { finding = false; SubtitleSearch.reset() }
    property real gone: 0                // when it was closed: the same click must not open it again
    onAboutToHide: gone = Date.now()
    function openFor(item, which) {
        if (Date.now() - gone < 250 && part === (which ?? "")) return
        part = which ?? ""
        const p = item.mapToItem(Overlay.overlay, item.width / 2, 0)
        const bar = controls
        x = Math.max(16, Math.min(bar.x + bar.width - width, p.x - width * (part ? .5 : .7))); y = Qt.binding(() => Math.max(70, bar.y - height - 10))
        open()
    }
    component Choice: ItemDelegate {
        id: c
        property bool on
        property string note
        width: parent?.width ?? 0; height: 42
        contentItem: Item {
            Icon { x: 2; name: "check"; size: 17; weight: 2.2; visible: c.on; color: Theme.accentInk; anchors.verticalCenter: parent.verticalCenter }
            Txt { x: 28; width: parent.width - 30; text: c.text; font.pixelSize: 15; font.weight: c.on ? Font.DemiBold : Font.Normal; anchors.verticalCenter: parent.verticalCenter }
        }
        background: Rectangle { radius: 11; color: c.hovered || c.visualFocus ? Theme.hover : "transparent" }
    }
    component Delay: Item {
        id: dl
        property real value
        property string label
        signal adjusted(real v)
        width: parent?.width ?? 0; height: 46
        Txt { text: dl.label; font.pixelSize: 14; color: Theme.ink2; anchors.verticalCenter: parent.verticalCenter; x: 10 }
        Row { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            IconBtn { size: 36; iconSize: 15; name: "minimise"; label: qsTr("Earlier"); onClicked: dl.adjusted(dl.value - .1) }
            Txt { width: 62; horizontalAlignment: Text.AlignHCenter; text: (dl.value > 0 ? "+" : "") + dl.value.toFixed(1) + " s"; font.pixelSize: 14; font.features: ({tnum: 1}); anchors.verticalCenter: parent.verticalCenter
                  TapHandler { onDoubleTapped: dl.adjusted(0) } }
            IconBtn { size: 36; iconSize: 15; name: "plus"; label: qsTr("Later"); onClicked: dl.adjusted(dl.value + .1) } }
    }
    contentItem: Flickable {
        contentHeight: content.implicitHeight + 44; interactive: contentHeight > height + 1
        clip: interactive; boundsBehavior: Flickable.StopAtBounds
        Row {
            id: content
            x: 22; y: 22; width: parent.width - 44; spacing: 24
            Column {
                visible: root.part !== "sound"
                width: root.part ? parent.width : (parent.width - 24) * .54
                Txt { text: root.finding ? qsTr("Find subtitles") : qsTr("Subtitles"); font.pixelSize: 18; font.weight: Font.Bold; bottomPadding: 10; leftPadding: 10 }
                Column {
                    visible: !root.finding; width: parent.width
                    ListView {
                        width: parent.width; height: Math.min(contentHeight, root.listMax); clip: true; boundsBehavior: Flickable.StopAtBounds
                        model: [{ id: 0, label: qsTr("Off") }].concat(Player.subtitleTracks)
                        ScrollBar.vertical: Bar {}
                        delegate: Choice { required property var modelData; width: ListView.view.width; text: modelData.label; on: Settings.subtitlesOn ? Player.subtitleTrack === modelData.id : modelData.id === 0
                                           onClicked: { Settings.subtitlesOn = modelData.id !== 0; if (modelData.id) Player.subtitleTrack = modelData.id } }
                    }
                    Delay { visible: Player.subtitleTrack > 0; label: qsTr("Timing"); value: Player.subtitleDelay; onAdjusted: v => Player.subtitleDelay = v }
                    Row { spacing: 8; topPadding: 10
                        Btn { size: 40; symbol: "folder"; text: qsTr("Open"); onClicked: { root.close(); App.pickSubtitle() } }
                        Btn { size: 40; symbol: "search"; text: qsTr("Find online"); onClicked: { root.finding = true; SubtitleSearch.search() } } }
                }
                Loader { active: root.finding; visible: active; width: parent.width; sourceComponent: SubtitleFinder { onDone: root.finding = false } }
            }
            Rectangle { visible: !root.part; width: 1; height: Math.max(parent.children[0].height, parent.children[2].height); color: Theme.line }
            Column {
                visible: root.part !== "subtitles"
                width: root.part ? parent.width : (parent.width - 24) * .46 - 26
                Txt { text: qsTr("Sound"); font.pixelSize: 18; font.weight: Font.Bold; bottomPadding: 10; leftPadding: 10 }
                ListView {
                    visible: Player.audioTracks.length > 0
                    width: parent.width; height: visible ? Math.min(contentHeight, root.listMax) : 0; clip: true; boundsBehavior: Flickable.StopAtBounds
                    model: [{ id: 0, label: qsTr("Off") }].concat(Player.audioTracks)
                    ScrollBar.vertical: Bar {}
                    delegate: Choice { required property var modelData; width: ListView.view.width; text: modelData.label; on: Player.audioTrack === modelData.id; onClicked: Player.audioTrack = modelData.id }
                }
                Txt { visible: Player.audioTracks.length === 0; text: qsTr("No sound in this film"); color: Theme.ink2; font.pixelSize: 15; leftPadding: 10; height: 40 }
                Delay { visible: Player.audioTracks.length > 0; label: qsTr("Timing"); value: Player.audioDelay; onAdjusted: v => Player.audioDelay = v }
                Row { visible: !!App.pickAudio; topPadding: 10; Btn { size: 40; symbol: "folder"; text: qsTr("Open"); onClicked: { root.close(); App.pickAudio() } } }
            }
        }
    }
}
