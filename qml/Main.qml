import QtQuick
import SyncPlay
import QtQuick.Window

Window {
    id: win
    width: 1440; height: 900
    // A bigger interface needs a bigger window, as far as the screen allows.
    minimumWidth: Math.min(860, Screen.desktopAvailableWidth); minimumHeight: Math.min(540, Screen.desktopAvailableHeight)
    visible: false                       // main() places and shows it (see NativeWindow)
    color: Theme.bg
    title: Player.hasMedia ? Player.title + " – SyncPlay" : "SyncPlay"

    // ---- what is showing
    readonly property bool playerOpen: (Player.hasMedia || Player.loading || test.player) && !browsing
    property bool browsing: false        // Home on top while a film stays loaded
    readonly property bool cinema: App.fullscreen || test.cinema
    readonly property bool framed: Theme.framed && !cinema
    readonly property string chatMode: cinema ? Settings.chatModeFullscreen : Settings.chatMode
    readonly property bool sideChat: chatMode === "side" && Session.active
    readonly property bool floatChat: playerOpen && Session.active && (chatMode === "float" || chatMode === "hidden" && Settings.chatPopups)
    readonly property bool sheetOpen: room.opened || settings.opened || dialogs.anyOpen
    readonly property real chatWidth: Math.max(300, Math.min(Settings.chatWidth, width * .42))

    // ---- the film and the picture behind the panels
    readonly property Item backdrop: blur.item ?? blank
    readonly property alias blank: blank
    readonly property rect stageRect: playerOpen ? filmRect : Qt.rect(0, 0, width, height)
    readonly property real sideSpace: sideChat && (framed || !Settings.chatOverVideo) ? chatWidth + (framed ? 24 : 32) : 0
    readonly property rect filmArea: framed
        ? Qt.rect(edge, titleBar.height + ring, width - 2 * edge - sideSpace, height - titleBar.height - 2 * ring - controls.framedHeight - (Theme.edge ? 0 : 8))
        : Qt.rect(0, 0, width - sideSpace, height)
    readonly property real edge: Theme.edge ? 0 : 28 + Theme.frameWidth
    readonly property real ring: Theme.frameWidth
    readonly property real dpr: screen?.devicePixelRatio ?? 1
    readonly property rect filmRect: {
        const a = filmArea, s = Player.videoSize
        if (!framed || Theme.edge || !(s.width > 0) || Player.aspect !== "auto") return a
        const r = s.width / s.height
        const w = Math.min(a.width, a.height * r), h = w / r
        const px = v => Math.round(v * dpr) / dpr   // whole points of the screen, or the edges look smeared
        return Qt.rect(px(a.x + (a.width - w) / 2), px(a.y + (a.height - h) / 2), px(w), px(h))
    }

    // ---- controls come and go
    readonly property bool canHide: playerOpen && !framed && Player.playing && !Player.loading
    property bool awake: true            // the pointer moved lately
    readonly property bool chrome: !canHide || awake || sheetOpen || tracks.opened || playlist.opened || filmMenu.opened || controls.busy || chatPanel.busy || floating.busy || test.active
    function wake() { awake = true; sleep.restart() }
    Timer { id: sleep; interval: 3000; running: win.canHide; onTriggered: win.awake = false }

    Rectangle {
        anchors.fill: parent
        visible: Theme.framed
        gradient: Gradient { GradientStop { position: 0; color: Theme.bg } GradientStop { position: 1; color: Theme.bg2 } }
    }

    Item {
        id: world
        anchors.fill: parent

        HomeArt {
            id: homeArt
            x: home.art.x; y: home.art.y; width: home.art.width; height: home.art.height
            visible: opacity > 0
            opacity: win.playerOpen ? 0 : 1
            Behavior on opacity { NumberAnimation { duration: Theme.ms(320); easing.type: Easing.OutCubic } }
        }
        FilmFrame { visible: Theme.framed && !win.playerOpen; target: homeArt }
        Rectangle { visible: win.playerOpen && !win.framed; anchors.fill: parent; color: "black" }
        Item {
            id: film
            x: win.filmRect.x; y: win.filmRect.y; width: win.filmRect.width; height: win.filmRect.height
            visible: win.playerOpen
            clip: win.framed && !Theme.edge
            VideoItem {
                id: video
                // mpv rounds the picture down to whole points, which can leave a black line in the frame:
                // one point more on every side puts it outside.
                anchors { fill: parent; margins: film.clip ? -1 / win.dpr : 0 }
            }
        }
        FilmFrame { visible: win.framed && win.playerOpen && !Theme.edge; target: film }

        Rectangle { id: blank; width: 4; height: 4; visible: false; layer.enabled: true }   // stand-in texture for solid panels
        Loader {
            id: blur
            active: Theme.blur
            sourceComponent: Backdrop { source: win.playerOpen ? video : homeArt.provider }
        }

        // A click on the film: pause; twice: full screen. Moves wake the controls.
        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
            cursorShape: win.chrome ? Qt.ArrowCursor : Qt.BlankCursor
            property point last
            onPositionChanged: m => { if (Math.abs(m.x - last.x) + Math.abs(m.y - last.y) > 1) { last = Qt.point(m.x, m.y); win.wake() } }
            onPressed: win.rest()
            onClicked: m => {
                if (m.button === Qt.RightButton) filmMenu.openAt(m.x, m.y)
                else if (m.button === Qt.MiddleButton) App.fullscreen = !App.fullscreen
                else if (win.playerOpen) single.restart()
            }
            onDoubleClicked: m => { if (m.button === Qt.LeftButton) { single.stop(); App.fullscreen = !App.fullscreen } }
            onWheel: w => { if (win.playerOpen) keys.volumeBy(w.angleDelta.y > 0 ? 5 : -5) }
            Timer { id: single; interval: Application.styleHints.mouseDoubleClickInterval * .6; onTriggered: Control.toggle() }
        }

        Home {
            id: home
            width: parent.width - (win.sideChat ? win.chatWidth + (Theme.framed ? 20 : 8) : 0); height: parent.height
            fullWidth: parent.width
            visible: opacity > 0
            enabled: !win.playerOpen
            opacity: win.playerOpen ? 0 : 1
            Behavior on opacity { NumberAnimation { duration: Theme.ms(220) } }
            onWatchTogether: Session.active && Session.isHost ? Session.copyInvite() : win.openRoom("host")
            onJoin: win.openRoom("join")
        }

        // Dark edges so white text and buttons stay readable on any picture.
        Rectangle {
            visible: win.playerOpen && !win.framed
            width: parent.width; height: 150
            opacity: win.chrome ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.ms(260) } }
            gradient: Gradient { GradientStop { position: 0; color: "#a8040c12" } GradientStop { position: 1; color: "transparent" } }
        }
        Rectangle {
            visible: win.playerOpen && !win.framed && (win.cinema || win.floatChat)
            anchors.bottom: parent.bottom
            width: parent.width; height: parent.height * .45
            opacity: win.chrome ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.ms(260) } }
            gradient: Gradient { GradientStop { position: 0; color: "transparent" } GradientStop { position: 1; color: "#99040c12" } }
        }

        Reactions {
            anchors { right: parent.right; bottom: parent.bottom; rightMargin: (win.sideChat ? win.chatWidth : 0) + 90; bottomMargin: 150 }
        }
        FilmStatus { x: film.x + (film.width - (win.sideChat && !win.sideSpace ? win.chatWidth + 20 : 0)) / 2; y: film.y + (win.framed ? 18 : 84) }
        StatsPanel { x: film.x + 24; y: film.y + (win.framed ? 24 : 84) }

        ControlBar {
            id: controls
            visible: win.playerOpen
            shown: win.chrome
            framed: win.framed
            x: win.framed ? (Theme.barFlat ? win.edge - Theme.frameWidth : 28) : win.cinema ? 32 : 20
            width: parent.width - x - (win.framed ? (Theme.barFlat ? win.edge - Theme.frameWidth : 28) + win.sideSpace
                                                  : win.cinema ? (win.sideChat ? win.chatWidth + 40 : 32) : win.sideChat ? win.chatWidth + 36 : 20)
            anchors.bottom: parent.bottom
            anchors.bottomMargin: win.framed ? (Theme.edge ? 0 : 22) : win.cinema ? 28 : 20
            onOpenTracks: item => tracks.openFor(item)
            onOpenMore: item => filmMenu.openFor(item)
            onOpenPlaylist: item => playlist.openFor(item)
        }
        FloatingChat {
            id: floating
            visible: win.floatChat
            shown: win.chrome
            popupsOnly: win.chatMode === "hidden"
            x: win.framed ? win.filmRect.x + 20 : controls.x
            width: Math.min(560, win.filmRect.width * .5)
            anchors.bottom: controls.top
            anchors.bottomMargin: win.framed ? Theme.frameWidth + 28 : 18
        }
        ChatPanel {
            id: chatPanel
            visible: x < parent.width
            x: win.sideChat ? parent.width - width - (Theme.edge && win.framed ? 0 : win.framed ? 28 : 20) : parent.width + 40
            y: win.framed ? titleBar.height : win.cinema ? 24 : 76
            width: win.chatWidth
            height: parent.height - y - (win.framed ? (Theme.edge ? 0 : 22) : win.cinema ? 28 : 20)
            opacity: win.cinema && !win.chrome ? 0 : 1
            Behavior on opacity { NumberAnimation { duration: Theme.ms(260) } }
            Behavior on x { enabled: win.active; NumberAnimation { duration: Theme.ms(300); easing.type: Easing.OutCubic } }
            onInvite: win.openRoom("host")
        }

        TitleBar {
            id: titleBar
            width: parent.width
            shown: win.chrome
            onBack: win.browsing = true
            onReturnToFilm: win.browsing = false
            onOpenRoom: win.openRoom("host")
            onOpenSettings: settings.open()
        }
        Toasts { id: toasts; anchors { top: parent.top; topMargin: 76; left: parent.left; leftMargin: win.framed ? win.edge : 24 } }
        Countdown { anchors.fill: film }
        DropTarget { anchors.fill: parent }
    }

    RoomSheet { id: room }
    SettingsSheet { id: settings }
    Dialogs { id: dialogs; onJoining: win.openRoom("join") }
    TracksMenu { id: tracks; controls: controls }
    FilmMenu { id: filmMenu; onOpenSettings: page => settings.show(page); onOpenPlaylist: playlist.openCentred(); onOpenRoom: win.openRoom("host"); onOpenLink: dialogs.askLink() ; onShowKeys: dialogs.showKeys() }
    PlaylistPanel { id: playlist }
    LinkMenu { id: linkMenu }

    Keys_ { id: keys; onAskLink: text => dialogs.askLink(text); onShowKeys: dialogs.showKeys(); onLeaveFullscreen: { if (App.fullscreen) App.fullscreen = false } }

    // Push to talk: B while no text field has the focus.
    Item {
        id: resting
        parent: win.contentItem
        focus: true
        property bool talking: false
        function talk(on) { if (on !== talking) { talking = on; Voice.pushToTalk(on) } }
        Keys.onPressed: e => { if (e.key === Qt.Key_B && !e.isAutoRepeat && Settings.pushToTalk) { talk(true); e.accepted = true } }
        Keys.onReleased: e => { if (e.key === Qt.Key_B && !e.isAutoRepeat && talking) { talk(false); e.accepted = true } }
        onActiveFocusChanged: if (!activeFocus) talk(false)   // the release goes to somebody else
    }

    readonly property alias controls: controls
    readonly property alias playlist: playlist
    readonly property alias links: linkMenu
    readonly property alias toasts: toasts
    // Takes the cursor out of the message box, so the keys belong to the film again.
    function rest() { resting.forceActiveFocus() }
    function openRoom(tab) { room.show(tab) }
    function openSettings(page) { settings.show(page ?? "") }
    function writeMessage() {
        if (chatMode === "hidden") Settings[cinema ? "chatModeFullscreen" : "chatMode"] = cinema ? "float" : "side"
        wake()
        Qt.callLater(() => sideChat ? chatPanel.composer.focusInput() : floating.composer.focusInput())
    }
    onActiveChanged: { if (!active) resting.talk(false); else if (sideChat) Session.chat.markRead() }

    Connections {
        target: Player
        // Not mediaChanged: that also comes when only the title arrives late.
        function onLoadingChanged() { if (Player.loading) win.browsing = false }
    }

    TestDriver { id: test; objectName: "test"; window: win; room: room; settings: settings; dialogs: dialogs; tracks: tracks; filmMenu: filmMenu; playlist: playlist; controls: controls }
}
