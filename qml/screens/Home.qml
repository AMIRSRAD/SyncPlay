import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

Item {
    id: root
    signal watchTogether; signal join
    property real fullWidth: width       // the picture may reach behind the chat
    // In somebody's room without a film: say what is on and how to get it.
    readonly property bool visiting: Session.active && !Session.isHost && !["joining", "starting"].includes(Session.state) && !Player.hasMedia
    readonly property bool hostPlays: visiting && Session.hostMediaTitle !== ""
    readonly property var latest: Library.latest
    readonly property bool returning: Library.count > 0
    readonly property real side: Math.max(28, Math.min(64, width * .045))
    readonly property bool low: height < 700
    // Text on the picture is always light; below it, framed themes use their own page.
    readonly property color ink: "#f2f8fa"
    readonly property color ink2: "#d3e0e5"
    // Where the picture goes: the whole window, or a frame above the shelf.
    readonly property rect art: Theme.framed ? Qt.rect(edge, 60 + ring, Math.round(width - 2 * edge), Math.round(Math.max(180, line.y - 60 - 2 * ring - 22))) : Qt.rect(0, 0, fullWidth, height)
    readonly property real ring: Theme.frameWidth
    readonly property real edge: Theme.edge ? 0 : 28 + ring

    Rectangle {
        x: root.art.x; y: root.art.y; width: root.art.width; height: root.art.height
        radius: Theme.framed && !Theme.edge ? (Theme.frameWidth > 0 ? Math.max(6, Theme.radius - 6) : Theme.radius) : 0
        gradient: Gradient { orientation: Gradient.Horizontal
            GradientStop { position: 0; color: "#d1040c12" } GradientStop { position: .48; color: "#59040c12" } GradientStop { position: .7; color: "#00040c12" } }
    }
    Rectangle {
        visible: !Theme.framed
        width: root.fullWidth; height: parent.height
        gradient: Gradient {
            GradientStop { position: .44; color: "#00040c12" } GradientStop { position: .7; color: "#b8040c12" } GradientStop { position: 1; color: "#f2040c12" } }
    }

    Column {
        id: hero
        x: Theme.framed ? root.art.x + 40 : root.side
        y: Theme.framed ? root.art.y + Math.max(16, (root.art.height - height) / 2) : shelf.visible ? (root.low ? 84 : Math.max(110, parent.height * .142)) : Math.max(76, (line.y - (again.shown ? 74 : 0) + 60 - height) / 2)
        width: Theme.framed ? root.art.width - 80 : parent.width - 2 * root.side
        spacing: 0
        Txt { text: root.hostPlays ? qsTr("Playing in %1").arg(Session.roomName || qsTr("this room")) : root.visiting ? qsTr("You are in") : root.returning ? qsTr("Continue where you stopped") : qsTr("Welcome to SyncPlay"); color: root.ink2; font.pixelSize: 17 }
        Txt {
            text: root.hostPlays ? Session.hostMediaTitle : root.visiting ? Session.roomName || qsTr("The room") : root.returning ? root.latest.title ?? "" : qsTr("Films are better together")
            color: root.ink
            font.family: Theme.display; font.weight: Theme.displayWeight
            font.pixelSize: root.low ? 42 : 54
            fontSizeMode: Text.HorizontalFit; minimumPixelSize: 30
            width: Math.min(parent.width, 1000)
            topPadding: 6; bottomPadding: 6; font.letterSpacing: Theme.display === "Figtree" ? -1 : 0
        }
        Txt {
            color: root.ink2; font.pixelSize: 17
            text: root.hostPlays ? (Session.canWatchHostFile ? qsTr("Watch it straight from the host, or open your own copy.") : qsTr("Open your copy of it and you will be in step.")) : root.visiting ? qsTr("The film starts here as soon as the host picks one.") : !root.returning ? qsTr("Play a file or a link, share the code, and watch in step while you chat and talk.")
                  : root.latest.leftText + "." + (root.latest.watchedWith ? " " + qsTr("Last watched with %1.").arg(root.latest.watchedWith) : "")
            width: Math.min(parent.width, 620); wrapMode: Text.WordWrap
        }
        Row {
            topPadding: 24; spacing: 12
            visible: !root.visiting
            Btn { kind: "primary"; symbol: root.returning ? "play" : "folder"; text: root.returning ? qsTr("Resume") : qsTr("Open a file")
                  onClicked: root.returning ? Control.open(root.latest.path) : App.pickMedia() }
            GlassBtn { symbol: Session.active ? "copy" : "people"; text: Session.active ? qsTr("Copy invite") : qsTr("Watch together"); onClicked: root.watchTogether() }
        }
        Row {
            visible: root.visiting
            topPadding: 24; spacing: 12
            Btn { visible: Session.canWatchHostFile; kind: "primary"; symbol: "play"; text: qsTr("Watch theirs"); onClicked: Session.watchHostFile() }
            Btn { kind: Session.canWatchHostFile ? "secondary" : "primary"; symbol: "folder"; text: qsTr("Open my copy"); onClicked: App.pickMedia() }
        }
    }

    // SyncPlay closed while a room was open: bring it back with the same code.
    Glass {
        visible: again.shown
        x: line.x; width: Math.min(line.width, again.width + 28); height: 62
        anchors.bottom: line.top; anchors.bottomMargin: 12
        radius: Math.min(18, Theme.radius)
        Row {
            id: again
            readonly property bool shown: !!Session.lastRoom.name && !Session.active
            anchors { verticalCenter: parent.verticalCenter; left: parent.left; leftMargin: 18 }
            spacing: 10
            Txt { anchors.verticalCenter: parent.verticalCenter; font.pixelSize: 15; rightPadding: 8
                  width: Math.min(implicitWidth, line.width - yes.width - no.width - 48); wrapMode: Text.WordWrap; maximumLineCount: 2
                  text: qsTr("%1 was open a moment ago. Friends can still come back with the same code.").arg(Session.lastRoom.name ?? "") }
            Btn { id: yes; size: 42; kind: "primary"; text: qsTr("Open it again"); onClicked: Session.reopenRoom() }
            Btn { id: no; size: 42; text: qsTr("No thanks"); onClicked: Session.forgetRoom() }
        }
    }

    // One line to start anything.
    Glass {
        id: line
        x: Theme.framed ? 28 : root.side; width: parent.width - 2 * x; height: 70
        anchors.bottom: shelf.visible ? shelf.top : parent.bottom
        anchors.bottomMargin: shelf.visible ? (root.low ? 18 : 30) : root.side
        radius: Math.min(20, Theme.radius)
        readonly property bool tight: width < 640
        readonly property var guess: input.text.trim() ? Session.inspect(input.text) : null
        readonly property bool isRoom: !!guess && guess.valid === true
        Row {
            anchors { fill: parent; margins: 10 }
            spacing: 8
            Btn { id: openBtn; size: 50; visible: root.returning && !root.visiting   // otherwise it is above already
                  symbol: "folder"; text: line.tight ? "" : qsTr("Open a file"); Accessible.name: qsTr("Open a file"); onClicked: App.pickMedia() }
            TextField {
                id: input
                width: parent.width - (openBtn.visible ? openBtn.width + 8 : 0) - action.width - 8; height: parent.height
                placeholderText: line.tight ? qsTr("Link or room code") : qsTr("Paste a video or YouTube link, or a room code")
                font.family: Theme.family; font.pixelSize: 16
                color: Theme.ink; placeholderTextColor: Theme.ink2
                selectionColor: Theme.accent; selectedTextColor: Theme.accentText
                leftPadding: 14; background: null; selectByMouse: true
                Accessible.name: placeholderText
                onAccepted: action.go()
            }
            Btn {
                id: action
                size: 50
                kind: input.text.trim() ? "primary" : "secondary"
                text: !input.text.trim() ? line.tight ? qsTr("Join") : qsTr("Join with a code") : line.isRoom ? qsTr("Join") : qsTr("Play")
                function go() {
                    const t = input.text.trim()
                    if (!t) root.join()
                    else if (line.isRoom) { Session.join(t); root.join(); input.clear() }
                    else { Control.open(t); input.clear() }
                }
                onClicked: go()
            }
        }
    }

    Column {
        id: shelf
        // Only if the words and buttons above still have their place.
        visible: Library.count > 1 && root.height > (Theme.framed ? 98 + 2 * root.ring : 84) + hero.height + 24 + (again.shown ? 74 : 0) + line.height + 38 + 39 + list.height
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: line.x; bottomMargin: root.low ? 20 : Theme.framed ? 24 : 40 }
        spacing: 14
        Txt { text: qsTr("Keep watching"); color: Theme.framed ? Theme.ink : root.ink; font.pixelSize: 19; font.weight: Font.Bold }
        ListView {
            id: list
            width: parent.width - (clip ? line.x : 0); height: cardWidth * .44 + 54
            // Whole cards that fill the row: 4 at the default size.
            readonly property int fit: Math.max(2, Math.round(line.width / 330))
            readonly property real cardWidth: (line.width - (fit - 1) * 20) / fit
            orientation: ListView.Horizontal
            model: Library
            clip: root.width < root.fullWidth     // the chat is beside it
            boundsBehavior: Flickable.StopAtBounds
            snapMode: ListView.SnapToItem
            delegate: PosterCard { readonly property bool above: path === (Library.latest.path ?? "")   // it is the big picture already
                                   width: above ? 0 : list.cardWidth + 20; rightPadding: 20; visible: !above; height: list.height
                                   ink: Theme.framed ? Theme.ink : root.ink; ink2: Theme.framed ? Theme.ink2 : root.ink2 }
            rightMargin: -20                      // the gap after the last card
            WheelHandler { onWheel: e => list.flick((e.angleDelta.y || e.angleDelta.x) * 12, 0) }
        }
    }
}
