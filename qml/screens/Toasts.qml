import QtQuick
import SyncPlay

// Short notes in the corner. Each one lives its own time; a click removes it, or takes back what was done.
Item {
    id: root
    width: 420; height: col.height
    ListModel { id: notes }
    Column {
        id: col
        spacing: 10
        move: Transition { NumberAnimation { property: "y"; duration: Theme.ms(180); easing.type: Easing.OutCubic } }
        Repeater {
            model: notes
            Glass {
                id: note
                required property int index
                required property string words
                required property string kind
                required property string undo         // the word on the button, "" = none
                readonly property color tone: kind === "good" ? Theme.good : kind === "warn" ? Theme.warn : kind === "bad" ? Theme.danger : Theme.accentInk
                radius: 14; strength: Math.max(.78, Theme.panelAlpha)
                width: Math.min(root.width, line.implicitWidth + 58 + (undo ? back.width + 6 : 0)); height: line.implicitHeight + 24
                Accessible.role: Accessible.AlertMessage; Accessible.name: words
                Icon { x: 14; anchors.verticalCenter: parent.verticalCenter; size: 18; weight: 2.2; color: note.tone; name: note.kind === "good" ? "check" : ["warn", "bad"].includes(note.kind) ? "warn" : "info" }
                Txt { id: line; x: 42; anchors.verticalCenter: parent.verticalCenter; width: Math.min(implicitWidth, root.width - 58 - (note.undo ? back.width + 6 : 0)); text: note.words; wrapMode: Text.WordWrap; font.weight: Font.Medium; font.pixelSize: 15 }
                NumberAnimation on opacity { from: 0; to: 1; duration: Theme.ms(180) }
                Timer { interval: Math.max(2600, Math.min(9000, 1400 + note.words.length * 65)) * (note.kind === "bad" ? 1.6 : 1); running: !area.containsMouse && !back.hovered; onTriggered: notes.remove(note.index) }
                MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: notes.remove(note.index) }
                Btn { id: back; visible: !!note.undo; anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter } size: 32; text: note.undo; onClicked: { root.takeBack(); notes.remove(note.index) } }
            }
        }
    }
    property var takeBack: () => {}
    function offer(text, undo, action) { takeBack = action; show(text, "good", undo) }
    function show(text, kind, undo) {
        if (!text) return
        for (let i = 0; i < notes.count; ++i) if (notes.get(i).words === text) notes.remove(i--)
        if (undo) for (let i = 0; i < notes.count; ++i) if (notes.get(i).undo) notes.remove(i--)  // only the last one can be taken back
        notes.append({ words: text, kind: kind || "info", undo: undo ?? "" })
        while (notes.count > 4) notes.remove(0)
    }
    Connections { target: App; function onToastRequested(text, kind) { root.show(text, kind) } }
    Connections { target: Player; function onFailed(message) { root.show(message, "bad") } }
}
