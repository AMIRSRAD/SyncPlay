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
    // Full screen keeps the chat as it is, unless somebody wants it otherwise there.
    readonly property bool chatApart: cinema && Settings.chatModeFullscreen !== "same"
    readonly property string chatMode: chatApart ? Settings.chatModeFullscreen : Settings.chatMode
    function setChatMode(mode) { Settings[chatApart ? "chatModeFullscreen" : "chatMode"] = mode }
    property string draft                // what is being written, whichever box it is written in
    readonly property bool sideChat: chatMode === "side" && Session.active
    readonly property bool floatChat: playerOpen && Session.active && (chatMode === "float" || chatMode === "hidden" && Settings.chatPopups)
    readonly property bool sheetOpen: room.opened || settings.opened || dialogs.anyOpen
    readonly property real chatWidth: Math.max(300, Math.min(Settings.chatWidth, width * .42))
    // The chat never lies on the film: it has a column of its own, and the film gets the rest.
    property real dock: sideChat ? 1 : 0 // 0 to 1 while it slides
    Behavior on dock { enabled: win.active || test.active; NumberAnimation { id: slide; duration: Theme.ms(260); easing.type: Easing.OutCubic } }
    // Every panel keeps the same distance from the window, the film and each other.
    readonly property bool carded: Theme.framed && !cinema
    readonly property real gap: carded ? (Theme.edge ? 0 : 28) : cinema ? 24 : 16
    readonly property real sideWidth: chatWidth + (carded ? 24 : 2 * gap)
    readonly property real sideSpace: Math.round(dock * sideWidth)

    // ---- the film and the picture behind the panels
    readonly property Item backdrop: blur.item ?? blank
    readonly property alias blank: blank
    readonly property rect stageRect: playerOpen ? filmRect : Qt.rect(0, 0, width, height)
    readonly property real edge: Theme.edge ? 0 : 28 + Theme.frameWidth
    readonly property real ring: Theme.frameWidth
    readonly property real dpr: screen?.devicePixelRatio ?? 1
    readonly property rect filmRect: filmBeside(sideSpace)
    function filmBeside(side) {
        const a = framed ? Qt.rect(edge, titleBar.height + ring, width - 2 * edge - side, height - titleBar.height - 2 * ring - controls.framedHeight - (Theme.edge ? 0 : 8))
                         : Qt.rect(0, 0, width - side, height)
        const s = Player.videoSize
        if (!framed || Theme.edge || !(s.width > 0) || Player.aspect !== "auto") return a
        const r = s.width / s.height
        const w = Math.min(a.width, a.height * r), h = w / r
        const px = v => Math.round(v * dpr) / dpr   // whole points of the screen, or the edges look smeared
        return Qt.rect(px(a.x + (a.width - w) / 2), px(a.y + (a.height - h) / 2), px(w), px(h))
    }

    // ---- controls come and go
    readonly property bool canHide: playerOpen && !framed && Player.playing && !Player.loading
    property bool awake: true            // the pointer moved lately
    readonly property bool chrome: !canHide || (controls.talk ? wanted : awake) || sheetOpen || tracks.opened || playlist.opened || filmMenu.opened || controls.busy || test.active && !test.quiet
    function wake() { awake = true; sleep.restart() }
    Timer { id: sleep; interval: 3000; running: win.canHide; onTriggered: win.awake = false }
    // With the small chat the line to write on stays, and a mouse that moves only makes it clear. The
    // controls come when somebody asks for them: at the bottom edge, with the arrow, or a click on the film.
    property bool wanted: true
    property bool high: false            // the pointer was last near the top, where the title bar is
    readonly property bool titled: chrome || controls.talk && awake && high
    function ask() { wanted = true; fold.interval = 2500; fold.restart() }
    Timer { id: fold; interval: 2500; running: win.canHide && win.wanted
            onTriggered: if (controls.busy || controls.overLine && !controls.composer.busy) restart(); else win.wanted = false }
    Timer { id: reach; interval: 120; onTriggered: win.ask() }      // not when the pointer only passes by
    Connections { target: controls; function onBusyChanged() { if (!controls.busy && win.wanted) { fold.interval = 1200; fold.restart() } } }

    Rectangle {
        anchors.fill: parent
        visible: Theme.framed
        gradient: Gradient { GradientStop { position: 0; color: Theme.bg } GradientStop { position: 1; color: Theme.bg2 } }
    }

    Item {
        id: world
        anchors.fill: parent

        // Push to talk: B, whatever has the focus in here; a text box that is being written in keeps it.
        property bool talking: false
        function talk(on) { if (on !== talking) { talking = on; Voice.pushToTalk(on) } }
        function isB(e) { return e.key === Qt.Key_B || e.nativeScanCode === 48 }   // the key itself, in any alphabet
        Keys.onPressed: e => { if (isB(e) && !e.isAutoRepeat && Settings.pushToTalk) { talk(true); e.accepted = true } }
        Keys.onReleased: e => { if (isB(e) && !e.isAutoRepeat && talking) { talk(false); e.accepted = true } }
        Item { id: resting; focus: true }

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
            clip: win.framed && !Theme.edge || slide.running
            VideoItem {
                id: video
                // While the chat slides, the finished picture is only scaled. It is drawn anew, and
                // sharp, once the film has its place.
                sliding: slide.running
                cover: Player.aspect === "fill"
                // In a room, where one click can bring it: made ready beforehand, or it would stand
                // still there the first time. The likeliest first: the chat, then full screen.
                sizesToCome: !Session.active ? [] : [win.filmBeside(0), win.filmBeside(win.sideWidth), Qt.rect(0, 0, Screen.width, Screen.height), Qt.rect(0, 0, Screen.width - win.chatWidth - 48, Screen.height)]
                // mpv rounds the picture down to whole points, which can leave a black line in the frame:
                // one point more on every side puts it outside.
                anchors { fill: parent; margins: win.framed && !Theme.edge ? -1 / win.dpr : 0 }
            }
        }
        FilmFrame { visible: win.framed && win.playerOpen && !Theme.edge; target: film }

        Rectangle { id: blank; width: 4; height: 4; visible: false; layer.enabled: true }   // stand-in texture for solid panels
        Loader {
            id: blur
            active: Theme.blur
            sourceComponent: Backdrop { source: win.playerOpen ? video : homeArt.provider }
        }

        // Beside the film its own light goes on, soft and dark, and the chat floats on it.
        Glass {
            visible: Theme.blur && win.playerOpen && win.dock > 0
            x: film.width; width: parent.width - x; height: parent.height
            tint: Theme.bg; strength: .5; radius: 0; borderWidth: 0; shadow: 0; shine: 0
        }

        // One click on the film only brings the controls: a pause stops it for everybody, so it takes
        // a button or a key. Twice: full screen. Moves wake the controls.
        MouseArea {
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton | Qt.MiddleButton
            cursorShape: win.chrome || win.awake ? Qt.ArrowCursor : Qt.BlankCursor
            property point last
            onPositionChanged: m => { if (Math.abs(m.x - last.x) + Math.abs(m.y - last.y) > 1) { last = Qt.point(m.x, m.y); win.wake(); follow(m.x, m.y) } }
            function follow(x, y) {
                win.high = y < 160
                const onLine = x >= controls.x && x < controls.x + controls.foldedWidth && y < controls.y + controls.height
                if (!controls.talk || y < controls.foldedTop || controls.folded && onLine) reach.stop()
                else if (win.chrome) win.ask()
                else if (!reach.running) reach.start()
            }
            onExited: reach.stop()
            onPressed: { win.rest(); win.wake(); win.ask() }
            onClicked: m => {
                if (m.button === Qt.RightButton) filmMenu.openAt(m.x, m.y)
                else if (m.button === Qt.MiddleButton) App.fullscreen = !App.fullscreen
            }
            onDoubleClicked: m => { if (m.button === Qt.LeftButton) App.fullscreen = !App.fullscreen }
            onWheel: w => { if (win.playerOpen) keys.volumeBy(w.angleDelta.y > 0 ? 5 : -5) }
        }

        Home {
            id: home
            width: parent.width - win.sideSpace; height: parent.height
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
            width: film.width; height: 150
            opacity: win.titled ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.ms(260) } }
            gradient: Gradient { GradientStop { position: 0; color: "#a8040c12" } GradientStop { position: 1; color: "transparent" } }
        }
        Rectangle {
            visible: win.playerOpen && !win.framed
            anchors.bottom: parent.bottom
            width: film.width; height: 260
            opacity: win.chrome ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.ms(260) } }
            gradient: Gradient { GradientStop { position: 0; color: "transparent" } GradientStop { position: 1; color: "#99040c12" } }
        }

        Reactions { x: film.x; y: film.y; width: film.width; height: Math.min(film.height, win.height - 150 - film.y) }
        FilmStatus { x: film.x + film.width / 2; y: film.y + (win.framed ? 18 : 84) }
        StatsPanel { x: film.x + 24; y: film.y + (win.framed ? 24 : 84) }

        ControlBar {
            id: controls
            visible: win.playerOpen
            shown: win.chrome
            framed: win.framed
            x: win.framed && Theme.barFlat ? win.edge - Theme.frameWidth : win.gap
            width: parent.width - 2 * x - win.sideSpace
            anchors.bottom: parent.bottom
            anchors.bottomMargin: win.framed ? (Theme.edge ? 0 : 22) : win.gap
            lit: win.awake || floating.speaking
            onUnfold: win.ask()
            onOpenTracks: (item, part) => tracks.openFor(item, part)
            onOpenMore: item => filmMenu.openFor(item)
            onOpenPlaylist: item => playlist.openFor(item)
        }
        FloatingChat {
            id: floating
            visible: win.floatChat
            writing: controls.composer.busy
            popupsOnly: win.chatMode === "hidden"
            x: win.framed ? win.filmRect.x + 20 : controls.x
            width: Math.min(560, win.filmRect.width * .5)
            // Down where the controls are, while those are away.
            anchors.bottom: parent.bottom
            anchors.bottomMargin: win.framed ? parent.height - win.filmRect.y - win.filmRect.height + 20 : win.chrome || controls.talk ? parent.height - controls.panelTop + 16 : 32
            Behavior on anchors.bottomMargin { NumberAnimation { duration: Theme.ms(260); easing.type: Easing.OutCubic } }
            onOpenChat: win.setChatMode("side")
        }
        ChatPanel {
            id: chatPanel
            visible: win.dock > 0
            x: parent.width - win.dock * (width + win.gap)
            y: win.cinema ? win.gap : titleBar.height
            width: win.chatWidth
            height: parent.height - y - (win.carded && !Theme.edge ? 22 : win.gap)
            onInvite: win.openRoom("host")
        }

        TitleBar {
            id: titleBar
            // In full screen there are no window buttons, and the chat goes up to the top.
            width: parent.width - (win.cinema ? win.sideSpace : 0)
            beside: win.carded || win.cinema ? 0 : win.sideSpace
            shown: win.titled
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

    // Subtitles move up while the controls, or the line to write on, are where they belong.
    Binding { target: Player; property: "subtitleLift"; value: win.playerOpen && !win.framed && (win.chrome || controls.talk) ? (win.height - controls.panelTop) / Math.max(1, win.filmRect.height) : 0 }

    onActiveFocusItemChanged: world.talk(false)               // the release goes to somebody else
    // Home's text box is gone once a film is open. Somebody writing in the chat goes on writing.
    onPlayerOpenChanged: Qt.callLater(() => { if (!keys.typing && !sheetOpen) rest() })

    readonly property alias controls: controls
    readonly property alias playlist: playlist
    readonly property alias links: linkMenu
    readonly property alias toasts: toasts
    // Takes the cursor out of the message box, so the keys belong to the film again.
    function rest() { resting.forceActiveFocus() }
    function openRoom(tab) { room.show(tab) }
    function openSettings(page) { settings.show(page ?? "") }
    function writeMessage() {
        if (chatMode === "hidden") setChatMode(cinema ? "float" : "side")
        if (chatMode === "float") browsing = false            // that chat is part of the film's picture
        wake()
        Qt.callLater(() => sideChat ? chatPanel.composer.focusInput() : controls.write())
    }
    onActiveChanged: { if (!active) world.talk(false); else if (sideChat) Session.chat.markRead() }

    Connections {
        target: Player
        // Not mediaChanged: that also comes when only the title arrives late.
        function onLoadingChanged() { if (Player.loading) win.browsing = false }
    }

    TestDriver { id: test; objectName: "test"; window: win; room: room; settings: settings; dialogs: dialogs; tracks: tracks; filmMenu: filmMenu; playlist: playlist; controls: controls }
}
