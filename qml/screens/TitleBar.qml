import QtQuick
import SyncPlay
import QtQuick.Window

// Our own title bar. App.setTitleBar makes Windows treat it as the real one
// (drag, snap layouts, double-click, system menu).
Item {
    id: root
    property bool shown: true
    signal back; signal returnToFilm; signal openRoom; signal openSettings
    readonly property Main win: Window.window as Main
    readonly property bool overFilm: win.playerOpen
    readonly property color ink: Theme.framed && !win.cinema ? Theme.ink : "#f2f8fa"

    height: 60
    opacity: shown ? 1 : 0
    visible: opacity > 0
    transform: Translate { y: root.shown ? 0 : -12; Behavior on y { NumberAnimation { duration: Theme.ms(260); easing.type: Easing.OutCubic } } }
    Behavior on opacity { NumberAnimation { duration: Theme.ms(260) } }

    Row {
        anchors { left: parent.left; leftMargin: root.overFilm ? 10 : 24; verticalCenter: parent.verticalCenter }
        spacing: root.overFilm ? 6 : 12
        IconBtn { visible: root.overFilm; name: "back"; label: qsTr("Home"); ink: root.ink; onClicked: root.back() }
        Logo { visible: !root.overFilm; anchors.verticalCenter: parent.verticalCenter }
        Txt {
            anchors.verticalCenter: parent.verticalCenter
            text: root.overFilm ? Player.title : "SyncPlay"
            color: root.ink
            font.family: root.overFilm ? Theme.display : Theme.family
            font.pixelSize: root.overFilm ? 18 : 17; font.weight: root.overFilm ? Math.max(600, Theme.displayWeight - 100) : Font.Bold
            width: Math.min(implicitWidth, root.width - right.width - 120)
        }
    }

    Row {
        id: right
        anchors { right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
        spacing: 12
        Btn {
            visible: root.win.browsing && Player.hasMedia
            size: 40; text: qsTr("Back to the film"); symbol: "play"
            onClicked: root.returnToFilm()
        }
        RoomPill { visible: Session.active; onClicked: root.openRoom() }
        Btn {
            visible: root.overFilm
            size: 42
            text: Session.active ? qsTr("Invite") : qsTr("Watch together")
            symbol: Session.active ? "" : "people"
            onClicked: Session.active && Session.isHost ? Session.copyInvite() : root.openRoom()
        }
        IconBtn { visible: Session.active && !root.overFilm && root.win.chatMode !== "side"; name: "chat"; badge: Session.chat.unread; label: qsTr("Show the chat"); ink: root.ink
                  onClicked: Settings.chatMode = "side" }
        IconBtn { name: "settings"; label: qsTr("Settings"); keys: "Ctrl+,"; ink: root.ink; onClicked: root.openSettings() }
        Row {
            visible: !root.win.cinema
            IconBtn { id: min; name: "minimise"; iconSize: 16; label: qsTr("Minimise"); ink: root.ink; onClicked: root.win.showMinimized() }
            IconBtn {
                id: max
                readonly property bool big: root.win.visibility === Window.Maximized
                name: big ? "restore" : "maximise"; iconSize: 16; label: big ? qsTr("Restore") : qsTr("Maximise"); ink: root.ink
                onClicked: big ? root.win.showNormal() : root.win.showMaximized()
            }
            IconBtn { id: close; name: "close"; iconSize: 16; label: qsTr("Close"); ink: hovered ? "#ffffff" : root.ink; fillHover: "#d13438"; onClicked: root.win.close() }
        }
    }
    Component.onCompleted: if (App.setTitleBar) { App.setTitleBar(root); App.setCaptionButtons(min, max, close) }
}
