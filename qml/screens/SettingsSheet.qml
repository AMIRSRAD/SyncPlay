import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

Popup {
    id: root
    property string page: "look"
    readonly property var pages: [
        { id: "look", text: qsTr("Look"), icon: "image" }, { id: "play", text: qsTr("Playback"), icon: "play" },
        { id: "picture", text: qsTr("Picture"), icon: "maximise" }, { id: "sound", text: qsTr("Sound"), icon: "volume" },
        { id: "subs", text: qsTr("Subtitles"), icon: "captions" }, { id: "room", text: qsTr("Watching together"), icon: "people" },
        { id: "voice", text: qsTr("Voice"), icon: "mic" }, { id: "about", text: qsTr("App"), icon: "info" }]
    function show(p) { if (pages.some(x => x.id === p)) page = p; open() }
    parent: Overlay.overlay
    modal: true; focus: true; padding: 0
    width: Math.min(960, parent.width - 40); height: Math.min(680, parent.height - 90)
    x: Math.round((parent.width - width) / 2); y: Math.round((parent.height - height) / 2) + 14
    enter: Transition { ParallelAnimation { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms(170) } NumberAnimation { property: "scale"; from: .97; to: 1; duration: Theme.ms(220); easing.type: Easing.OutCubic } } }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms(120) } }
    // The film stays visible while colours and subtitles are being adjusted.
    Overlay.modal: Rectangle { color: ["picture", "subs"].includes(root.page) ? "transparent" : Theme.dark ? "#66040c12" : "#55201d18" }
    background: Glass { radius: Math.min(28, Theme.radius + 6); strength: Math.max(.74, Theme.panelAlpha); MouseArea { anchors.fill: parent } }
    contentItem: Item {
        Flickable {                      // scrolls when the window is low
            x: 16; width: 216; height: parent.height
            topMargin: 26; bottomMargin: 16; contentHeight: nav.height
            clip: true; boundsBehavior: Flickable.StopAtBounds
        Column {
            id: nav
            width: parent.width; spacing: 2
            Txt { text: qsTr("Settings"); font.pixelSize: 26; font.family: Theme.display; font.weight: Theme.displayWeight; leftPadding: 14; bottomPadding: 14 }
            Repeater {
                model: root.pages
                AbstractButton {
                    id: tab
                    required property var modelData
                    width: nav.width; height: 44; hoverEnabled: true; focusPolicy: Qt.TabFocus
                    Accessible.role: Accessible.PageTab; Accessible.name: modelData.text; Accessible.selected: root.page === modelData.id
                    onClicked: root.page = modelData.id
                    contentItem: Item {
                        Icon { x: 14; name: tab.modelData.icon; size: 18; color: root.page === tab.modelData.id ? Theme.accentInk : Theme.ink2; anchors.verticalCenter: parent.verticalCenter }
                        Txt { x: 46; text: tab.modelData.text; font.weight: root.page === tab.modelData.id ? Font.Bold : Font.Medium; anchors.verticalCenter: parent.verticalCenter }
                    }
                    background: Rectangle { radius: Theme.radiusM - 1; color: root.page === tab.modelData.id ? Theme.fill : tab.hovered ? Theme.hover : "transparent"; Focus { shown: tab.visualFocus; radius: Theme.radiusM + 2 } }
                }
            }
        }
        }
        Rectangle { x: 248; width: 1; height: parent.height; color: Theme.line }
        IconBtn { anchors { right: parent.right; top: parent.top; margins: 14 } name: "close"; iconSize: 17; label: qsTr("Close"); onClicked: root.close(); z: 2 }
        Flickable {
            id: flick
            anchors { left: parent.left; leftMargin: 284; right: parent.right; rightMargin: 36; top: parent.top; bottom: parent.bottom }
            topMargin: 28; bottomMargin: 28
            contentHeight: loader.height; clip: true; boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: Bar { parent: flick.parent; anchors { right: parent.right; rightMargin: 8 } y: 64; height: flick.height - 80 }
            Loader {
                id: loader
                width: flick.width
                source: ({ look: "SetLook", play: "SetPlayback", picture: "SetPicture", sound: "SetSound", subs: "SetSubtitles", room: "SetRoom", voice: "SetVoice", about: "SetApp" })[root.page] + ".qml"
                onSourceChanged: flick.contentY = -28
            }
        }
    }
    onOpened: Voice.testing = page === "voice" && !App.testMode
    onClosed: Voice.testing = false
}
