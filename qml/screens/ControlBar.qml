import QtQuick
import SyncPlay
import QtQuick.Window
import QtQuick.Controls.Basic

// With the small chat a line to write on; where we are in the film; the film's buttons.
Item {
    id: root
    property bool shown: true
    property bool framed: false
    readonly property bool flat: framed && Theme.barFlat
    readonly property Main win: Window.window as Main
    readonly property bool talk: Session.active && win.chatMode === "float"
    readonly property bool busy: hover.hovered || seek.dragging || faces.opened || speeds.opened || shapes.opened || composer.busy
    readonly property alias tracksButton: tracksBtn
    readonly property alias composer: composer
    // Less room, fewer buttons. What goes is still in the menu behind "More".
    readonly property bool roomy: row.width >= 830
    readonly property bool small: row.width < 650
    readonly property real framedHeight: height + (flat ? 8 : 24)
    signal openTracks(Item item, string part); signal openMore(Item item); signal openPlaylist(Item item)
    function write() { composer.focusInput() }

    readonly property real lift: talk ? 53 : 0      // the line to write on
    height: 108 + lift
    opacity: shown ? 1 : 0
    enabled: shown
    transform: Translate { y: root.shown ? 0 : 18; Behavior on y { NumberAnimation { duration: Theme.ms(260); easing.type: Easing.OutCubic } } }
    Behavior on opacity { NumberAnimation { duration: Theme.ms(220) } }

    component Key: IconBtn { size: 40; anchors.verticalCenter: parent?.verticalCenter }
    component ShortMenu: PopMenu { y: -implicitHeight - 68 - root.lift;    /* above the bar, not over the timeline */ closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent }

    HoverHandler { id: hover }
    // On top of everything, or the buttons would take the click and this would never see it. It only looks.
    Item { y: root.lift; width: parent.width; height: 108; z: 99; PointHandler { onActiveChanged: if (active) root.win.rest() } }
    MouseArea { anchors.fill: parent; acceptedButtons: Qt.LeftButton | Qt.RightButton }   // clicks here never reach the film
    Glass { anchors.fill: parent; visible: !root.flat; tint: Theme.bar }

    Item {
        id: row
        readonly property real side: root.flat && !Theme.edge ? 0 : 18
        anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: side; rightMargin: side; topMargin: 12 + root.lift }
        height: 90
        Txt {
            id: now
            width: Math.max(52, implicitWidth); height: 30
            text: App.time(seek.shownTime); font.pixelSize: 14; font.features: ({tnum: 1}); font.family: Theme.mono
        }
        SeekBar { id: seek; anchors { left: now.right; right: left_.left; leftMargin: 12; rightMargin: 12 } }
        Txt {
            id: left_
            property bool remaining: true
            anchors.right: parent.right
            width: Math.max(58, implicitWidth); height: 30; horizontalAlignment: Text.AlignRight
            text: Player.isLive ? qsTr("Live") : !seek.usable ? "" : remaining ? "-" + App.time(Math.max(0, seek.total - seek.shownTime)) : App.time(seek.total)
            color: Player.isLive ? Theme.danger : Theme.ink
            font.pixelSize: 14; font.features: ({tnum: 1}); font.family: Theme.mono
            TapHandler { onTapped: left_.remaining = !left_.remaining }
            HoverHandler { cursorShape: Qt.PointingHandCursor }
        }

        // How it plays on the left, the film's own buttons in the middle, what you hear and see on the right.
        Row {
            id: ways
            anchors { left: parent.left; leftMargin: -8; bottom: parent.bottom }
            height: 48
            Key {
                id: speed
                visible: row.width >= 440
                width: Math.max(40, rate.implicitWidth + 16)
                label: qsTr("Speed"); keys: "[  ]"; active: Player.speed !== 1
                onClicked: speeds.opened ? speeds.close() : speeds.open()
                Txt { id: rate; anchors.centerIn: parent; text: Number(Player.speed.toFixed(2)) + "×"; font.pixelSize: 15; font.weight: Font.DemiBold; color: speed.active ? Theme.accentInk : Theme.ink }
                ShortMenu {
                    id: speeds
                    Repeater { model: [.5, .75, 1, 1.25, 1.5, 1.75, 2]; MenuRow { required property real modelData; checkable: true; checked: Math.abs(Player.speed - modelData) < .01; text: modelData === 1 ? qsTr("Normal") : modelData + "×"; onTriggered: Control.setSpeed(modelData) } }
                }
            }
            Key {
                visible: root.roomy
                name: "shape"; label: qsTr("Shape of the picture"); active: Player.aspect !== "auto"
                onClicked: shapes.opened ? shapes.close() : shapes.open()
                ShortMenu {
                    id: shapes
                    Repeater { model: [["auto", qsTr("As the film")], ["fill", qsTr("Fill the window")], ["16:9", "16:9"], ["4:3", "4:3"], ["21:9", "21:9"], ["1:1", "1:1"]]
                               MenuRow { required property var modelData; checkable: true; checked: Player.aspect === modelData[0]; text: modelData[1]; onTriggered: Player.aspect = modelData[0] } }
                }
            }
            Key { visible: !root.small; name: "list"; label: qsTr("Up next"); keys: "L"; onClicked: root.openPlaylist(this) }
            Key {                        // with the chat hidden its row of reactions is hidden too
                id: react
                visible: Session.active && root.win.chatMode === "hidden"
                name: "smile"; label: qsTr("React"); active: faces.opened
                onClicked: faces.opened ? faces.close() : faces.open()
                Popup { id: faces; closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent; x: (react.width - width) / 2; y: -height - 68; width: 292; height: 64; padding: 10; margins: 10
                        background: Glass { radius: 20 }
                        contentItem: EmojiRow {} }
            }
        }
        Row {
            id: transport
            // In the middle of the bar, or of what the two sides leave when that is too narrow.
            readonly property real first: ways.x + ways.width + 4
            readonly property real last: tools.x - width - 4
            x: Math.round(last < first ? (first + last) / 2 : Math.max(first, Math.min(last, (parent.width - width) / 2)))
            anchors.bottom: parent.bottom
            height: 48; spacing: root.roomy ? 2 : 0
            Key { visible: root.roomy; name: "stop"; label: qsTr("Stop and close the film"); enabled: Player.hasMedia; onClicked: Player.closeMedia() }
            Key { visible: !root.small || Player.hasPrevious; name: "previous"; label: qsTr("Previous"); keys: "P"; enabled: Player.hasPrevious; onClicked: Player.previous() }
            Key { visible: !root.small; name: "jumpBack"; mark: "10"; iconSize: 25; label: qsTr("Back 10 seconds"); keys: "J"; onClicked: Control.seekBy(-10) }
            PlayButton { size: 52; anchors.verticalCenter: parent.verticalCenter }
            Key { visible: !root.small; name: "jumpForward"; mark: "10"; iconSize: 25; label: qsTr("Forward 10 seconds"); keys: "Ctrl →"; onClicked: Control.seekBy(10) }
            Key { visible: !root.small || Player.hasNext; name: "next"; label: qsTr("Next"); keys: "N"; enabled: Player.hasNext; onClicked: Player.next() }
            Item { visible: root.roomy; width: 40; height: 1 }      // across from Stop, so that Play is in the very middle
        }
        Row {
            id: tools
            anchors { right: parent.right; rightMargin: -8; bottom: parent.bottom }
            height: 48
            Key { id: tracksBtn; name: "captions"; label: root.small ? qsTr("Subtitles and sound") : qsTr("Subtitles"); keys: "S"; onClicked: root.openTracks(this, root.small ? "" : "subtitles") }
            Key { visible: !root.small; name: "note"; label: qsTr("Sound track"); keys: "D"; onClicked: root.openTracks(this, "sound") }
            CallButton { visible: Session.active; size: 40; anchors.verticalCenter: parent.verticalCenter }
            Key { visible: Voice.active && root.roomy && root.win.chatMode !== "side"; name: "hangup"; label: qsTr("Leave the call"); ink: Theme.danger; onClicked: Voice.stop() }
            Key {
                visible: Session.active
                name: root.win.chatMode === "side" ? "side" : "chat"
                active: root.win.chatMode !== "hidden"
                badge: root.win.chatMode === "hidden" ? Session.chat.unread : 0
                label: root.win.chatMode === "side" ? qsTr("Chat beside the film") : root.win.chatMode === "float" ? qsTr("Small chat") : qsTr("Chat hidden")
                keys: "C"
                onClicked: root.nextChatMode()
            }
            Key { name: "more"; label: qsTr("More"); onClicked: root.openMore(this); weightBoost: true }
            Key {
                name: Settings.muted || Settings.volume === 0 ? "mute" : "volume"; iconSize: 21
                label: Settings.muted ? qsTr("Sound on") : qsTr("Mute"); keys: "M"
                onClicked: Settings.muted = !Settings.muted
            }
            Track {
                id: vol
                visible: !root.small; quiet: true
                label: qsTr("Volume")
                width: root.roomy ? 92 : 64; to: Math.max(100, Settings.volume); value: Settings.muted ? 0 : Settings.volume
                anchors.verticalCenter: parent.verticalCenter
                onMoved: { Settings.volume = value; if (Settings.muted) Settings.muted = false }
                WheelHandler { onWheel: e => { Settings.volume = Math.max(0, Math.min(130, Settings.volume + (e.angleDelta.y > 0 ? 5 : -5))) } }
                Tip { shown: vol.hovered || vol.pressed; text: Math.round(Settings.muted ? 0 : Settings.volume) + "%" }
            }
            Key { name: App.fullscreen ? "window" : "full"; label: App.fullscreen ? qsTr("Leave full screen") : qsTr("Full screen"); keys: "F"; onClicked: App.fullscreen = !App.fullscreen }
        }
    }

    // Small chat: a line of its own, as wide as the bar. No box: the bar itself is the box.
    Item {
        id: line
        visible: root.talk
        anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: row.side; rightMargin: row.side }
        height: 53
        WriteLine { on: composer.busy; x: root.flat ? 0 : Theme.borderWidth - row.side; width: parent.width - 2 * x; anchors.bottom: parent.bottom }
        Composer { id: composer; slim: true; x: -8; width: quick.x - x - 13; anchors.verticalCenter: parent.verticalCenter }
        Rectangle { width: 1; height: 20; anchors { right: quick.left; rightMargin: 6; verticalCenter: parent.verticalCenter } color: Theme.line }
        EmojiRow { id: quick; width: 228; glyph: 21; anchors { right: parent.right; rightMargin: -6; verticalCenter: parent.verticalCenter } }
    }
    function nextChatMode() {
        const order = ["side", "float", "hidden"]
        win.setChatMode(order[(order.indexOf(win.chatMode) + 1) % 3])
    }
}
