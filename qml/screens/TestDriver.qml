import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Puts the window into a given state for screenshots: --ui=player,theme=pop (test runs only).
// open= takes the whole path of a film.
QtObject {
    id: root
    property var window; property var room; property var settings; property var dialogs
    property var tracks; property var filmMenu; property var playlist; property var controls
    readonly property string spec: {
        if (!App.testMode) return ""
        const a = Application.arguments.find(s => s.startsWith("--ui="))
        return a ? a.slice(5) : ""
    }
    readonly property var parts: spec.split(",")
    readonly property bool active: spec !== ""
    readonly property bool player: parts.some(p => ["player", "cinema"].includes(p) || p.startsWith("open="))
    property bool quiet: parts.includes("quiet")       // nobody touches the mouse: the controls may go
    readonly property bool cinema: parts.includes("cinema")

    Component.onCompleted: {
        if (!App.testMode) return
        for (const p of parts) if (p.startsWith("size=")) { const [w, h] = p.slice(5).split("x"); window.width = w; window.height = h }
        start.start()
    }
    // at=<seconds>:<what>:<value>   does something later: pause, play, seek, say, react, speed, leave, chat, size
    property Component later: Component { Timer {
        property string what; property string arg
        running: true
        onTriggered: what === "pause" ? Control.pause() : what === "play" ? Control.play() : what === "seek" ? Control.seek(Number(arg)) : what === "say" ? Session.chat.send(arg)
                   : what === "react" ? Session.react(arg) : what === "speed" ? Control.setSpeed(Number(arg)) : what === "leave" ? Session.leave() : what === "watch" ? Session.watchHostFile() : what === "press" ? root.press(arg)
                   : what === "size" ? (window.width = Number(arg.split("x")[0]), window.height = Number(arg.split("x")[1]))
                   : what === "chat" ? (console.log("report: chat now", arg), window.setChatMode(arg)) : console.log("report: unknown", what)
    } }
    property Timer roomReporter: Timer { interval: 200; repeat: true; running: root.parts.includes("roomlog")
        onTriggered: console.log("room", Date.now(), Session.state, Session.code, "people", Session.peopleCount, "pos", Player.position.toFixed(3), Player.playing ? "playing" : "paused", "speed", Player.speed,
                                 "sync", Session.syncState, Session.driftMs.toFixed(0), "file", Session.fileState, "chat", Session.chat.count, "via", Session.via, "enc", Session.encrypted, Session.error) }
    // press=<name>: the visible button with that accessible name
    function press(name) {
        const look = it => { if (it?.Accessible.name === name && it.clicked) return it; if (!it?.visible) return null
                             for (const c of it.children) { const f = look(c); if (f) return f } return null }
        const b = look(window.contentItem) ?? look(window.contentItem.Overlay.overlay)
        if (b) b.clicked(); else console.log("report: no button", name)
    }
    property Timer reporter: Timer { interval: 1000; repeat: true; running: root.parts.includes("report")
        onTriggered: { Player.statsOn = true; console.log("report at", Player.position.toFixed(2), Player.stats.map(s => s.name + "=" + s.value).join("; ")) } }
    property Timer start_: Timer { id: start; interval: 250; onTriggered: root.run() }
    function run() {
        for (const p of parts) {
            const [k, v] = p.split("=")
            if (k === "open") { if (!Player.hasMedia) Player.open(v) }
            else if (k === "home") window.browsing = true
            else if (k === "say") Session.chat.send(v)
            else if (k === "name") Settings.nickname = v
            else if (k === "host") Session.host()
            else if (k === "join") Session.join(v.replace(/\+/g, "="))
            else if (k === "at") { const [t, what, arg] = v.split(":"); later.createObject(root, { interval: Number(t) * 1000, what: what, arg: arg ?? "" }) }
            else if (k === "play") Control.play()
            else if (k === "seek") Player.seek(Number(v))
            else if (k === "theme") Settings.theme = v
            else if (k === "set") { const [n, x] = v.split(":"); Settings[n] = x === "true" ? true : x === "false" ? false : isNaN(x) ? x : Number(x) }
            else if (k === "room") room.show(v ?? "host")
            else if (k === "settings") settings.show(v ?? "")
            else if (k === "dialog") dialogs.test(v)
            else if (k === "link") window.links.follow(v)
            else if (k === "press") later.createObject(root, { interval: 500, what: "press", arg: v.replace(/_/g, " ") })
            else if (k === "tracks") tracks.openFor(controls.tracksButton)
            else if (k === "menu") filmMenu.openAt(300, 200)
            else if (k === "playlist") playlist.openCentred()
            else if (k === "toast") { App.toast("Invite copied. Send it to your friends.", "good"); App.toast("Nima lost the connection", "warn") }
        }
    }
}
