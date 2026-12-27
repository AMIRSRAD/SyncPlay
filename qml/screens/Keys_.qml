import QtQuick
import SyncPlay
import QtQuick.Window

// Keyboard. Window-wide shortcuts pause by themselves while someone types: text fields take
// plain letters first (ShortcutOverride), and Space/arrows are only used when nothing has focus.
Item {
    id: root
    signal askLink(string text); signal showKeys; signal leaveFullscreen
    readonly property var win: Window.window
    readonly property bool typing: { const i = win?.activeFocusItem; return !!i && i.cursorPosition !== undefined && !i.readOnly }
    // A button or slider reached with Tab keeps the keys that work it.
    readonly property var tabbed: { const i = win?.activeFocusItem; return i?.visualFocus ? i : null }
    readonly property bool onSlider: tabbed?.stepSize !== undefined
    readonly property bool film: Player.hasMedia && !typing && !win?.sheetOpen
    function volumeBy(n) {
        const v = Math.max(0, Math.min(130, Math.round((Settings.muted ? 0 : Settings.volume) + n)))
        Settings.muted = false; Settings.volume = v; Player.osd(qsTr("Volume %1").arg(v))
    }
    component K: Shortcut { context: Qt.WindowShortcut; enabled: root.film }
    function playPause() { Player.ended ? (Control.seek(0), Control.play()) : Control.toggle() }
    K { sequence: "K"; autoRepeat: false; onActivated: root.playPause() }
    K { sequence: "Space"; enabled: root.film && !root.tabbed; autoRepeat: false; onActivated: root.playPause() }
    K { sequence: "Left"; enabled: root.film && !root.onSlider; onActivated: Control.seekBy(-Settings.seekStep) }
    K { sequence: "Right"; enabled: root.film && !root.onSlider; onActivated: Control.seekBy(Settings.seekStep) }
    K { sequences: ["Ctrl+Left", "J"]; onActivated: Control.seekBy(-10) }
    K { sequences: ["Ctrl+Right"]; onActivated: Control.seekBy(10) }
    K { sequence: "Shift+Left"; onActivated: Control.seekBy(-60) }
    K { sequence: "Shift+Right"; onActivated: Control.seekBy(60) }
    K { sequence: "Up"; enabled: root.film && !root.onSlider; onActivated: root.volumeBy(5) }
    K { sequence: "Down"; enabled: root.film && !root.onSlider; onActivated: root.volumeBy(-5) }
    K { sequence: "Ctrl+Up"; onActivated: root.volumeBy(10) }
    K { sequence: "Ctrl+Down"; onActivated: root.volumeBy(-10) }
    K { sequence: "M"; onActivated: { Settings.muted = !Settings.muted; Player.osd(Settings.muted ? qsTr("Sound off") : qsTr("Sound on")) } }
    K { sequence: "Home"; onActivated: Control.seek(0) }
    Repeater {                           // 0 to 9: tenths of the film
        model: 10
        Item { required property int index
               K { sequence: String(index); enabled: root.film && Player.duration > 0 && !Player.isLive; onActivated: Control.seek(Player.duration * index / 10) } }
    }
    K { sequence: "N"; enabled: root.film && Player.hasNext; onActivated: Player.next() }
    K { sequence: "P"; enabled: root.film && Player.hasPrevious; onActivated: Player.previous() }
    K { sequence: "."; onActivated: Player.stepFrame(1) }
    K { sequence: ","; onActivated: Player.stepFrame(-1) }
    K { sequence: "["; onActivated: Control.setSpeed(Math.max(.25, Math.round((Player.speed - .25) * 4) / 4)) }
    K { sequence: "]"; onActivated: Control.setSpeed(Math.min(4, Math.round((Player.speed + .25) * 4) / 4)) }
    K { sequence: "Backspace"; onActivated: Control.setSpeed(1) }
    K { sequence: "S"; onActivated: Player.cycleSubtitle() }
    K { sequence: "D"; onActivated: Player.cycleAudio() }
    K { sequence: "A"; onActivated: Player.toggleLoopPoint() }
    K { sequence: "I"; onActivated: Player.statsOn = !Player.statsOn }
    K { sequence: "Ctrl+S"; onActivated: Player.screenshot() }
    K { sequence: "L"; onActivated: root.win.playlist.openCentred() }
    K { sequence: "C"; enabled: root.film && Session.active; onActivated: root.win.controls.nextChatMode() }
    K { sequences: ["Return", "T"]; enabled: root.film && Session.active; onActivated: root.win.writeMessage() }
    K { sequence: "V"; enabled: !root.typing && Voice.active; onActivated: Voice.muted = !Voice.muted }
    K { sequence: "R"; enabled: !root.typing; onActivated: root.win.openRoom("host") }
    K { sequences: ["F", "Alt+Return"]; enabled: !root.typing; onActivated: App.fullscreen = !App.fullscreen }
    K { sequence: "F11"; enabled: true; context: Qt.ApplicationShortcut   // also while a sheet is open
        onActivated: App.fullscreen = !App.fullscreen }
    K { sequence: "Esc"; enabled: !root.win?.sheetOpen; onActivated: root.leaveFullscreen() }
    K { sequence: "F1"; enabled: true; context: Qt.ApplicationShortcut; onActivated: root.showKeys() }
    K { sequence: "Ctrl+O"; enabled: true; onActivated: App.pickMedia() }
    K { sequence: "Ctrl+U"; enabled: true; onActivated: root.askLink("") }
    K { sequence: "Ctrl+,"; enabled: true; onActivated: root.win.openSettings() }
    K { sequence: "Ctrl+V"; enabled: !root.typing; onActivated: { const t = App.clipboardText().split("\n")[0].trim().replace(/^["']+|["']+$/g, ""); if (/^syncplay:/i.test(t)) Control.open(t); else if (/^[a-z]+:\/\//i.test(t)) root.askLink(t) } }
}
