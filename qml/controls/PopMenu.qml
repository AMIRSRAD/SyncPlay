import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// A menu in the look of the panels.
Menu {
    id: root
    padding: 7
    margins: 12
    overlap: 4
    implicitWidth: {
        let w = 210
        for (let i = 0; i < count; ++i) { const it = itemAt(i); if (it) w = Math.max(w, it.implicitWidth) }
        return Math.min(380, w + 2 * padding)
    }
    enter: Transition { ParallelAnimation { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms(120) } NumberAnimation { property: "scale"; from: .97; to: 1; duration: Theme.ms(140); easing.type: Easing.OutCubic } } }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms(90) } }
    background: Glass { radius: Math.min(16, Theme.radius); strength: Math.max(.82, Theme.panelAlpha) }
    delegate: MenuRow {}
}
