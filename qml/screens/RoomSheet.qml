import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

Sheet {
    id: root
    title: Session.active ? (Session.isHost ? qsTr("Your room") : Session.roomName || qsTr("The room")) : qsTr("Watch together")
    property string tab: "host"
    readonly property bool working: ["starting", "joining"].includes(Session.state)
    function show(which) {
        tab = which
        open()
        if (which === "host" && !Session.active && Settings.nickname) Session.host()
        if (which === "join") Qt.callLater(() => code.input.forceActiveFocus())
    }
    onOpened: Session.lookingNearby = true
    onClosed: Session.lookingNearby = false

    Segments {
        visible: !Session.active || Session.state === "joining"
        options: [{ id: "host", text: qsTr("Host") }, { id: "join", text: qsTr("Join") }]
        current: root.tab
        onPicked: id => { if (Session.state === "joining") Session.leave(); root.tab = id }
    }

    // ---- what went wrong last time
    Item { width: 1; height: 16; visible: !!Session.error }
    Rectangle {
        visible: !!Session.error
        width: parent.width; height: visible ? oops.implicitHeight + 24 : 0; radius: Theme.radiusM
        color: Qt.rgba(Theme.danger.r, Theme.danger.g, Theme.danger.b, .14)
        Icon { x: 14; name: "warn"; color: Theme.danger; anchors.verticalCenter: parent.verticalCenter }
        Txt { id: oops; anchors { left: parent.left; leftMargin: 46; right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter } text: Session.error; wrapMode: Text.WordWrap; font.pixelSize: 15; color: Theme.ink }
    }

    // ---- first time: a name
    Column {
        visible: !Session.active && root.tab === "host"
        width: parent.width; topPadding: 22; spacing: 20
        Field { id: hostName; label: qsTr("Your name"); placeholder: qsTr("What friends will see"); text: Settings.nickname; onFinished: Settings.nickname = text.trim(); onAccepted: if (openBtn.enabled) openBtn.clicked() }
        Btn { id: openBtn; width: parent.width; kind: "primary"; text: qsTr("Open a room"); symbol: "people"; enabled: hostName.text.trim(); busy: Session.state === "starting"; onClicked: { hostName.finish(); Session.host() } }
        Txt { width: parent.width; wrapMode: Text.WordWrap; font.pixelSize: 14; color: Theme.ink2; text: qsTr("You get a short code to share. Whoever joins sees the same moment of the film as you.") }
    }

    // ---- join
    Column {
        visible: (!Session.active || Session.state === "joining") && root.tab === "join"
        width: parent.width; topPadding: 22; spacing: 20
        Field { id: joinName; label: qsTr("Your name"); placeholder: qsTr("What friends will see"); text: Settings.nickname; onFinished: Settings.nickname = text.trim() }
        Field {
            id: code
            readonly property var guess: text.trim() ? Session.inspect(text) : null
            label: qsTr("Room code, password or invite link"); size: 21; text: Settings.lastJoin
            placeholder: "K7M2-QX4P"
            hint: guess?.hint ?? ""; bad: !!guess && guess.valid === false && text.length > 7
            onAccepted: if (joinBtn.enabled) joinBtn.clicked()
        }
        Btn {
            id: joinBtn
            width: parent.width; kind: "primary"; busy: Session.state === "joining"
            text: busy ? qsTr("Looking for the room") : qsTr("Join")
            enabled: code.text.trim() && joinName.text.trim() && (code.guess?.valid ?? true)
            onClicked: { joinName.finish(); Session.join(code.text) }   // a click does not leave the name box
        }
        Column {
            width: parent.width; visible: Session.nearbyRooms.length > 0; spacing: 8
            Txt { text: qsTr("On this network"); font.weight: Font.DemiBold; font.pixelSize: 15 }
            Repeater {
                model: Session.nearbyRooms
                AbstractButton {
                    id: near
                    required property var modelData
                    width: parent.width; height: 68; hoverEnabled: true; focusPolicy: Qt.TabFocus
                    Accessible.name: qsTr("Join %1").arg(modelData.name)
                    onClicked: { joinName.finish(); Session.joinNearby(modelData.address, code.text) }
                    background: Rectangle { radius: Theme.radiusM; color: near.hovered ? Theme.fillHover : Theme.fill; Focus { shown: near.visualFocus; radius: Theme.radiusM + 3 } }
                    contentItem: Item {
                        Avatar { id: av; x: 14; anchors.verticalCenter: parent.verticalCenter; size: 40; initial: near.modelData.name.charAt(0); color: "#ffb4a2" }
                        Column { anchors { left: av.right; leftMargin: 14; right: ask.left; rightMargin: 10; verticalCenter: parent.verticalCenter }
                            Txt { width: parent.width; text: near.modelData.name; font.weight: Font.DemiBold }
                            Txt { width: parent.width; font.pixelSize: 14; color: Theme.ink2; text: (near.modelData.title ? near.modelData.title + ", " : "") + qsTr("%n people", "", near.modelData.people) } }
                        Txt { id: ask; anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter } text: qsTr("Ask to join"); font.weight: Font.Bold; font.pixelSize: 15; color: Theme.accentInk }
                    }
                }
            }
        }
    }

    // ---- in a room
    Column {
        visible: Session.active && Session.state !== "joining" && Session.state !== "starting"
        width: parent.width
        Item {
            width: parent.width; height: 118
            visible: !!Session.code
            Column {
                anchors.verticalCenter: parent.verticalCenter
                Txt { text: qsTr("Room code"); font.pixelSize: 15; color: Theme.ink2 }
                Txt { text: Session.code; font.pixelSize: 40; font.weight: Math.max(700, Theme.displayWeight); font.family: Theme.mono; font.letterSpacing: 2
                      TapHandler { onTapped: { App.copyText(Session.code); App.toast(qsTr("Code copied"), "good") } } HoverHandler { cursorShape: Qt.PointingHandCursor } }
                Txt { text: Session.isHost ? qsTr("Anyone with the code or link can join.") : qsTr("Share it to bring someone in."); font.pixelSize: 14; color: Theme.ink2 }
            }
            Btn { anchors { right: parent.right; verticalCenter: parent.verticalCenter } kind: "primary"; symbol: "copy"; text: qsTr("Copy invite"); onClicked: Session.copyInvite() }
        }
        Row {
            visible: Session.isHost; x: -12; spacing: 2; bottomPadding: 6
            // These need an address: a code alone does not help them.
            Btn { kind: "quiet"; size: 38; symbol: "link"; text: qsTr("Link for Android or SyncPlay 1"); onClicked: Session.copyInvite1x() }
            Btn { kind: "quiet"; size: 38; symbol: "repeat"; text: qsTr("New code"); onClicked: Session.newCode() }
        }
        Repeater {                       // how friends can reach this room
            model: Session.isHost ? Session.reach : []
            Item {
                id: road
                required property var modelData
                visible: modelData.state !== "off" && modelData.state !== "ready" || modelData.kind === "internet"
                width: parent.width; height: visible ? Math.max(30, how.implicitHeight + 10) : 0
                readonly property color tone: modelData.state === "ready" ? Theme.good : modelData.state === "failed" ? Theme.warn : Theme.ink2
                Spinner { visible: road.modelData.state === "working"; size: 16; color: road.tone; anchors.verticalCenter: parent.verticalCenter }
                Icon { visible: road.modelData.state !== "working"; size: 17; weight: 2.2; name: road.modelData.state === "ready" ? "check" : "warn"; color: road.tone; anchors.verticalCenter: parent.verticalCenter }
                Txt { id: how; wrapMode: Text.WordWrap; x: 28; width: parent.width - 28 - (road.modelData.state === "failed" && road.modelData.kind === "internet" ? 96 : 0); text: road.modelData.text; font.pixelSize: 15; color: Theme.ink2; anchors.verticalCenter: parent.verticalCenter }
                Btn { visible: road.modelData.state === "failed" && road.modelData.kind === "internet"; anchors { right: parent.right; verticalCenter: parent.verticalCenter } size: 32; kind: "quiet"; text: qsTr("Try again"); onClicked: Session.retryInternet() }
            }
        }
        Item { width: 1; height: 12 }
        Toggle { visible: Session.isHost; title: qsTr("Keep this code"); detail: qsTr("Your next rooms have it too, so friends can join without asking"); on: Settings.keepCode; onFlipped: v => Settings.keepCode = v }
        Toggle { visible: Session.isHost; title: qsTr("Friends on other networks"); detail: qsTr("Works over the internet, no router setup"); on: Settings.internetRooms; onFlipped: v => Settings.internetRooms = v }
        Toggle { visible: Session.isHost; title: qsTr("Everyone can control"); detail: qsTr("Guests can pause, skip and change speed"); on: Settings.guestsCanControl; onFlipped: v => Settings.guestsCanControl = v }
        Toggle { visible: Session.isHost; title: qsTr("Wait for everyone"); detail: qsTr("Pause while somebody's film is loading"); on: Settings.waitForEveryone; onFlipped: v => Settings.waitForEveryone = v }
        Rectangle { width: parent.width; height: 1; color: Theme.line }
        Item {
            width: parent.width; height: 56
            Txt { text: qsTr("In the room"); font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
            Row { anchors { right: parent.right; verticalCenter: parent.verticalCenter } spacing: 4
                CallButton {}
                IconBtn { visible: Voice.active; name: "hangup"; label: qsTr("Leave the call"); ink: Theme.danger; onClicked: Voice.stop() } }
        }
        PeopleList { width: parent.width }
        Item { width: 1; height: 18 }
        Btn {
            visible: Session.isHost && Player.hasMedia
            width: parent.width; kind: "primary"; symbol: "play"
            text: Player.playing ? qsTr("Back to the film") : Session.peopleCount > 1 ? (Session.everyoneReady ? qsTr("Start the film") : qsTr("Start without waiting")) : qsTr("Play")
            onClicked: { if (!Player.playing) Session.peopleCount > 1 ? Session.startTogether() : Control.play(); root.close() }
        }
        Btn { visible: Session.isHost && !Player.hasMedia; width: parent.width; kind: "primary"; symbol: "folder"; text: qsTr("Choose a film"); onClicked: { root.close(); App.pickMedia() } }
        Btn { visible: !Session.isHost && Player.hasMedia; width: parent.width; kind: Session.ready ? "secondary" : "primary"; symbol: "check"; text: Session.ready ? qsTr("You are ready") : qsTr("I'm ready"); onClicked: Session.ready = !Session.ready }
        FileNotice { width: parent.width }
        Btn { width: parent.width; kind: "quiet"; size: 46; ink: Theme.danger; text: Session.isHost ? qsTr("Close the room") : qsTr("Leave the room"); onClicked: { Session.leave(); root.close() } }
    }
}
