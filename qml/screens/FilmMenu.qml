import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

PopMenu {
    id: root
    signal openSettings(string page); signal openPlaylist; signal openRoom; signal openLink; signal showKeys
    parent: Overlay.overlay
    function openAt(x, y) { popup(x, y) }
    property real gone: 0                // see TracksMenu
    onAboutToHide: gone = Date.now()
    function openFor(item) { if (Date.now() - gone < 250) return; const p = item.mapToItem(Overlay.overlay, item.width, 0); popup(p.x - implicitWidth, p.y - implicitHeight - 10) }
    MenuRow { symbol: "folder"; text: qsTr("Open a file"); keys: "Ctrl+O"; onTriggered: App.pickMedia() }
    MenuRow { symbol: "link"; text: qsTr("Open a link"); keys: "Ctrl+U"; onTriggered: root.openLink() }
    MenuRow { symbol: "list"; text: qsTr("Up next"); keys: "L"; onTriggered: root.openPlaylist() }
    MenuLine {}
    PopMenu {
        title: qsTr("Speed"); icon.name: "speed"
        Repeater { model: [.5, .75, 1, 1.25, 1.5, 1.75, 2]; MenuRow { required property real modelData; checkable: true; checked: Math.abs(Player.speed - modelData) < .01; text: modelData === 1 ? qsTr("Normal") : modelData + "×"; onTriggered: Control.setSpeed(modelData) } }
    }
    PopMenu {
        title: qsTr("Shape of the picture"); icon.name: "maximise"
        Repeater { model: [["auto", qsTr("As the film")], ["fill", qsTr("Fill the window")], ["16:9", "16:9"], ["4:3", "4:3"], ["21:9", "21:9"], ["1:1", "1:1"]]
                   MenuRow { required property var modelData; checkable: true; checked: Player.aspect === modelData[0]; text: modelData[1]; onTriggered: Player.aspect = modelData[0] } }
        MenuLine {}
        MenuRow { symbol: "repeat"; text: qsTr("Turn sideways"); onTriggered: Player.rotation = (Player.rotation + 90) % 360 }
    }
    PopMenu {
        id: chapterMenu
        title: qsTr("Chapters"); icon.name: "list"; enabled: Player.chapters.length > 0
        Repeater { model: Player.chapters; MenuRow { required property var modelData; required property int index; text: modelData.title || qsTr("Chapter %1").arg(index + 1); keys: App.time(modelData.time); onTriggered: Control.seek(modelData.time) } }
    }
    MenuRow { symbol: "repeat"; keys: "A"; text: Player.loopStart < 0 ? qsTr("Repeat from here") : Player.loopEnd < 0 ? qsTr("Repeat up to here") : qsTr("Stop repeating the part"); onTriggered: Player.toggleLoopPoint() }
    MenuRow { symbol: "camera"; text: qsTr("Save this picture"); keys: "Ctrl+S"; enabled: Player.hasVideo; onTriggered: Player.screenshot() }
    MenuLine {}
    MenuRow { symbol: "people"; text: Session.active ? qsTr("The room") : qsTr("Watch together"); keys: "R"; onTriggered: root.openRoom() }
    MenuRow { visible: Session.active && !Session.isHost; height: visible ? implicitHeight : 0; symbol: "repeat"; text: qsTr("Sync again"); onTriggered: Session.resync() }
    MenuRow { symbol: "info"; checkable: true; checked: Player.statsOn; text: qsTr("Playback details"); keys: "I"; onTriggered: Player.statsOn = !Player.statsOn }
    MenuRow { symbol: "settings"; text: qsTr("Settings"); keys: "Ctrl+,"; onTriggered: root.openSettings("") }
    MenuRow { symbol: "smile"; text: qsTr("Keyboard shortcuts"); keys: "F1"; onTriggered: root.showKeys() }
    MenuRow { symbol: "close"; text: qsTr("Stop and close the film"); enabled: Player.hasMedia; onTriggered: Player.closeMedia() }
}
