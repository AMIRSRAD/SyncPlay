import QtQuick
import SyncPlay

// Emoji that float up over the film, always inside it. This item is as big as the film above the controls.
Item {
    id: root
    Component {
        id: one
        Item {
            id: e
            property string emoji
            property string who
            readonly property real room: Math.min(root.width / 2, Math.max(60, name.width / 2 + 12))      // from its middle to the edge
            readonly property real start: root.width * (.58 + Math.random() * .24)
            readonly property real end: start + (Math.random() - .5) * 90
            readonly property real rise: Math.min(420, root.height * .7)
            property real middle: start
            property real up: 0
            width: 72; height: 72
            x: Math.max(room, Math.min(root.width - room, middle)) - width / 2
            y: root.height - height - 24 - up * rise
            opacity: 0
            Txt { id: face; anchors.centerIn: parent; text: e.emoji; font.pixelSize: 57; scale: .36 }   // drawn large and never stretched: see Emoji
            Txt { id: name; anchors { top: parent.bottom; horizontalCenter: parent.horizontalCenter } width: Math.min(160, implicitWidth); text: e.who; font.pixelSize: 13; font.weight: Font.DemiBold; color: "#ffffff"; style: Text.Raised; styleColor: "#90000000" }
            ParallelAnimation {
                running: true
                NumberAnimation { target: e; property: "up"; to: 1; duration: 2400; easing.type: Easing.OutQuad }
                NumberAnimation { target: e; property: "middle"; to: e.end; duration: 2400; easing.type: Easing.InOutSine }
                NumberAnimation { target: face; property: "scale"; to: 1; duration: 500; easing.type: Easing.OutBack }
                SequentialAnimation { NumberAnimation { target: e; property: "opacity"; to: 1; duration: 160 } PauseAnimation { duration: 1300 } NumberAnimation { target: e; property: "opacity"; to: 0; duration: 900 } }
                onFinished: e.destroy()
            }
        }
    }
    Connections { target: Session
        function onReactionShown(emoji, sender) { if (root.children.length < 24) one.createObject(root, { emoji: emoji, who: sender }) } }
}
