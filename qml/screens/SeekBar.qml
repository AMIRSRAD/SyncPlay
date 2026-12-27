import QtQuick
import SyncPlay

// The timeline: buffered part, chapters, A-B loop, a preview picture under the pointer.
Item {
    id: root
    readonly property real total: Math.max(0, Player.duration)
    readonly property bool usable: total > 0
    readonly property bool dragging: area.pressed && usable
    property real dragTime: 0
    readonly property real shownTime: dragging ? dragTime : pending >= 0 ? pending : Player.position
    // The place just asked for: the knob waits there instead of jumping back until the film arrives.
    property real pending: -1
    readonly property real hoverTime: usable ? Math.max(0, Math.min(1, area.mouseX / width)) * total : 0
    height: 30

    Connections { target: Player; function onSeekLanded() { root.pending = -1 } function onMediaChanged() { root.pending = -1 } }
    Timer { interval: 4000; running: root.pending >= 0; onTriggered: root.pending = -1 }

    Item {
        id: groove
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width
        height: area.containsMouse || root.dragging ? 7 : 4
        Behavior on height { NumberAnimation { duration: Theme.ms(110) } }
        Rectangle { anchors.fill: parent; radius: height / 2; color: Theme.track }
        Rectangle {
            visible: Player.isStream && root.usable
            height: parent.height; radius: height / 2; color: Theme.track
            width: root.usable ? parent.width * Math.min(1, Player.bufferedTo / root.total) : 0
        }
        Rectangle {
            visible: Player.loopStart >= 0
            readonly property real a: root.usable ? Player.loopStart / root.total : 0
            readonly property real b: Player.loopEnd > 0 && root.usable ? Player.loopEnd / root.total : a
            x: a * parent.width; width: Math.max(3, (b - a) * parent.width)
            y: -5; height: parent.height + 10; radius: 3; color: Theme.accent; opacity: .35
        }
        Rectangle {
            height: parent.height; radius: height / 2; color: Theme.trackOn
            width: root.usable ? Math.max(height, parent.width * Math.min(1, root.shownTime / root.total)) : 0
        }
        Repeater {
            model: root.usable ? Player.chapters : []
            Rectangle {
                required property var modelData
                visible: modelData.time > 1
                x: modelData.time / root.total * groove.width - 1
                width: 2.5; height: groove.height
                color: Theme.framed ? Theme.bar : "#c0071017"
            }
        }
    }
    Rectangle {
        id: knob
        visible: root.usable
        anchors.verticalCenter: parent.verticalCenter
        x: Math.max(0, Math.min(1, root.shownTime / root.total)) * root.width - width / 2
        width: 16; height: 16; radius: 8
        opacity: area.containsMouse || root.dragging ? 1 : 0     // at rest only the line
        Behavior on opacity { NumberAnimation { duration: Theme.ms(110) } }
        color: Theme.dark ? "#ffffff" : Theme.trackOn
        border.width: Theme.dark ? 0 : 3; border.color: "#ffffff"
        scale: root.dragging ? 1.25 : area.containsMouse ? 1.1 : 1
        Behavior on scale { NumberAnimation { duration: Theme.ms(110) } }
    }
    MouseArea {
        id: area
        anchors.fill: parent; anchors.topMargin: -4; anchors.bottomMargin: -4
        hoverEnabled: true
        enabled: root.usable
        cursorShape: Qt.PointingHandCursor
        preventStealing: true
        Accessible.role: Accessible.Slider
        Accessible.name: qsTr("Position in the film")
        property real anchorX; property real anchorTime
        function at(m) {                 // Shift: four times finer
            if (m.modifiers & Qt.ShiftModifier) return Math.max(0, Math.min(root.total, anchorTime + (m.x - anchorX) / width * root.total * .25))
            anchorX = m.x; anchorTime = Math.max(0, Math.min(1, m.x / width)) * root.total
            return anchorTime
        }
        onPressed: m => { root.dragTime = at(m); Control.scrub(root.dragTime) }
        onPositionChanged: m => { if (pressed) { root.dragTime = at(m); Control.scrub(root.dragTime) } }
        onReleased: { root.pending = root.dragTime; Control.seek(root.dragTime) }
    }

    // Preview card
    Glass {
        id: card
        readonly property real time: root.dragging ? root.dragTime : root.hoverTime
        readonly property var chapter: {
            let c = null
            for (const k of Player.chapters) if (k.time <= time) c = k
            return c
        }
        property string picture
        visible: opacity > 0
        opacity: (area.containsMouse || root.dragging) && root.usable ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms(110) } }
        width: picture ? 212 : Math.max(86, words.implicitWidth + 28); height: (picture ? 122 : 0) + words.implicitHeight + 14
        x: Math.max(0, Math.min(root.width - width, time / Math.max(1, root.total) * root.width - width / 2))
        y: -height - 12
        radius: 14; strength: Math.max(Theme.panelAlpha, .8)
        onTimeChanged: if (opacity > 0 && Settings.seekPreviews) ask.restart()
        Timer { id: ask; interval: 45; onTriggered: Player.requestPreview(card.time) }
        Connections { target: Player
            function onPreviewReady(time, source) { card.picture = source }
            function onMediaChanged() { card.picture = "" } }
        Image { visible: card.picture; source: card.picture; x: 6; y: 6; width: 200; height: 116; fillMode: Image.PreserveAspectFit; cache: false }
        Column {
            id: words
            anchors { bottom: parent.bottom; bottomMargin: 6; horizontalCenter: parent.horizontalCenter }
            Txt { visible: !!card.chapter?.title; text: card.chapter?.title ?? ""; font.pixelSize: 14; font.weight: Font.DemiBold
                  width: Math.min(implicitWidth, 196); anchors.horizontalCenter: parent.horizontalCenter }
            Txt { text: App.time(card.time); font.pixelSize: 14; color: card.chapter?.title ? Theme.ink2 : Theme.ink
                  font.features: ({tnum: 1}); anchors.horizontalCenter: parent.horizontalCenter }
        }
    }
}
