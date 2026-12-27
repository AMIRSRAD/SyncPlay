import QtQuick
import SyncPlay
import QtQuick.Window
import QtQuick.Controls.Basic

Item {
    id: root
    property bool shown: true
    property bool framed: false
    readonly property bool flat: framed && Theme.barFlat
    readonly property bool busy: hover.hovered || seek.dragging || faces.opened
    readonly property alias tracksButton: tracksBtn
    readonly property real framedHeight: flat ? 122 : 146
    readonly property bool small: width < 640
    readonly property bool tight: width < 540
    readonly property Main win: Window.window as Main
    signal openTracks(Item item); signal openMore(Item item); signal openPlaylist(Item item)

    height: flat ? 114 : 122
    opacity: shown ? 1 : 0
    enabled: shown
    transform: Translate { y: root.shown ? 0 : 18; Behavior on y { NumberAnimation { duration: Theme.ms(260); easing.type: Easing.OutCubic } } }
    Behavior on opacity { NumberAnimation { duration: Theme.ms(220) } }

    HoverHandler { id: hover }
    // On top of everything, or the buttons would take the click and this would never see it. It only looks.
    Item { anchors.fill: parent; z: 99; PointHandler { onActiveChanged: if (active) root.win.rest() } }
    MouseArea { anchors.fill: parent; acceptedButtons: Qt.LeftButton | Qt.RightButton }   // clicks here never reach the film
    Glass { anchors.fill: parent; visible: !root.flat; tint: Theme.bar }

    Item {
        anchors { fill: parent; leftMargin: root.flat && !Theme.edge ? 0 : 20; rightMargin: root.flat && !Theme.edge ? 0 : 20; topMargin: 12; bottomMargin: 10 }
        Txt {
            id: now
            width: Math.max(52, implicitWidth); height: 30
            text: App.time(seek.shownTime); font.pixelSize: 15; font.features: ({tnum: 1}); font.family: Theme.mono
        }
        SeekBar { id: seek; anchors { left: now.right; right: left_.left; leftMargin: 12; rightMargin: 12 } }
        Txt {
            id: left_
            property bool remaining: true
            anchors.right: parent.right
            width: Math.max(58, implicitWidth); height: 30; horizontalAlignment: Text.AlignRight
            text: Player.isLive ? qsTr("Live") : !seek.usable ? "" : remaining ? "-" + App.time(Math.max(0, seek.total - seek.shownTime)) : App.time(seek.total)
            color: Player.isLive ? Theme.danger : Theme.ink
            font.pixelSize: 15; font.features: ({tnum: 1}); font.family: Theme.mono
            TapHandler { onTapped: left_.remaining = !left_.remaining }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
        }
        Row {
            anchors { left: parent.left; bottom: parent.bottom }
            height: 56; spacing: 4
            PlayButton { anchors.verticalCenter: parent.verticalCenter }
            Item { width: 4; height: 1 }
            IconBtn { visible: Player.hasPrevious; name: "previous"; label: qsTr("Previous"); keys: "P"; anchors.verticalCenter: parent.verticalCenter; onClicked: Player.previous() }
            IconBtn { visible: Player.hasNext; name: "next"; label: qsTr("Next"); keys: "N"; anchors.verticalCenter: parent.verticalCenter; onClicked: Player.next() }
            IconBtn { visible: !root.small; name: "jumpBack"; mark: "10"; iconSize: 23; label: qsTr("Back 10 seconds"); keys: "J"; anchors.verticalCenter: parent.verticalCenter; onClicked: Control.seekBy(-10) }
            IconBtn { visible: !root.small; name: "jumpForward"; mark: "10"; iconSize: 23; label: qsTr("Forward 10 seconds"); keys: "Ctrl →"; anchors.verticalCenter: parent.verticalCenter; onClicked: Control.seekBy(10) }
            IconBtn {
                name: Settings.muted || Settings.volume === 0 ? "mute" : "volume"
                label: Settings.muted ? qsTr("Sound on") : qsTr("Mute"); keys: "M"
                anchors.verticalCenter: parent.verticalCenter
                onClicked: Settings.muted = !Settings.muted
            }
            Track {
                id: vol
                visible: !root.tight
                label: qsTr("Volume")
                width: root.small ? 70 : 100; to: Math.max(100, Settings.volume); value: Settings.muted ? 0 : Settings.volume
                anchors.verticalCenter: parent.verticalCenter
                onMoved: { Settings.volume = value; if (Settings.muted) Settings.muted = false }
                WheelHandler { onWheel: e => { Settings.volume = Math.max(0, Math.min(130, Settings.volume + (e.angleDelta.y > 0 ? 5 : -5))) } }
                Tip { shown: vol.hovered || vol.pressed; text: Math.round(Settings.muted ? 0 : Settings.volume) + "%" }
            }
            Btn { visible: Player.speed !== 1; size: 36; kind: "quiet"; text: Player.speed.toFixed(2).replace(/0$/, "") + "×"; anchors.verticalCenter: parent.verticalCenter
                  onClicked: Control.setSpeed(1); Tip { shown: parent.hovered; text: qsTr("Back to normal speed") } }
        }
        Row {
            anchors { right: parent.right; bottom: parent.bottom }
            height: 56; spacing: 4
            CallButton { visible: Session.active && !root.small; anchors.verticalCenter: parent.verticalCenter }
            IconBtn { visible: Voice.active && !root.small && root.win.chatMode !== "side"; name: "hangup"; label: qsTr("Leave the call"); ink: Theme.danger; anchors.verticalCenter: parent.verticalCenter; onClicked: Voice.stop() }
            IconBtn {                    // with the chat hidden its row of reactions is hidden too
                id: react
                visible: Session.active && root.win.chatMode === "hidden"
                name: "smile"; label: qsTr("React"); active: faces.opened; anchors.verticalCenter: parent.verticalCenter
                onClicked: faces.opened ? faces.close() : faces.open()
                Popup { id: faces; closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent; x: (react.width - width) / 2; y: -height - 18; width: 292; height: 64; padding: 10; margins: 10
                        background: Glass { radius: 20 }
                        contentItem: EmojiRow {} }
            }
            IconBtn {
                visible: Session.active
                name: root.win.chatMode === "side" ? "side" : "chat"
                active: root.win.chatMode !== "hidden"
                badge: root.win.chatMode === "hidden" ? Session.chat.unread : 0
                label: root.win.chatMode === "side" ? qsTr("Chat beside the film") : root.win.chatMode === "float" ? qsTr("Chat over the film") : qsTr("Chat hidden")
                keys: "C"; anchors.verticalCenter: parent.verticalCenter
                onClicked: root.nextChatMode()
            }
            IconBtn { visible: Player.playlist.length > 1 && !root.small; name: "list"; label: qsTr("Up next"); keys: "L"; anchors.verticalCenter: parent.verticalCenter; onClicked: root.openPlaylist(this) }
            IconBtn { id: tracksBtn; name: "captions"; label: qsTr("Subtitles and sound"); keys: "S"; anchors.verticalCenter: parent.verticalCenter; onClicked: root.openTracks(this) }
            IconBtn { name: "more"; label: qsTr("More"); anchors.verticalCenter: parent.verticalCenter; onClicked: root.openMore(this); weightBoost: true }
            IconBtn { name: App.fullscreen ? "window" : "full"; label: App.fullscreen ? qsTr("Leave full screen") : qsTr("Full screen"); keys: "F"
                      anchors.verticalCenter: parent.verticalCenter; onClicked: App.fullscreen = !App.fullscreen }
        }
    }
    function nextChatMode() {
        const order = ["side", "float", "hidden"], key = win.cinema ? "chatModeFullscreen" : "chatMode"
        Settings[key] = order[(order.indexOf(win.chatMode) + 1) % 3]
    }
}
