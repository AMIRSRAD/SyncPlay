import QtQuick
import SyncPlay

// Emoji that float up over the film.
Item {
    id: root
    width: 1; height: 1
    Component {
        id: one
        Txt {
            id: e
            property real drift: (Math.random() - .5) * 90
            property real start: (Math.random() - .5) * 120
            font.pixelSize: 57           // drawn large and never stretched: see Emoji
            x: start; opacity: 0
            ParallelAnimation {
                running: true
                NumberAnimation { target: e; property: "y"; from: 30; to: -420; duration: 2400; easing.type: Easing.OutQuad }
                NumberAnimation { target: e; property: "x"; to: e.start + e.drift; duration: 2400; easing.type: Easing.InOutSine }
                NumberAnimation { target: e; property: "scale"; from: .36; to: 1; duration: 500; easing.type: Easing.OutBack }
                SequentialAnimation { NumberAnimation { target: e; property: "opacity"; to: 1; duration: 160 } PauseAnimation { duration: 1300 } NumberAnimation { target: e; property: "opacity"; to: 0; duration: 900 } }
                onFinished: e.destroy()
            }
            Txt { anchors { top: parent.bottom; horizontalCenter: parent.horizontalCenter } text: e.who; font.pixelSize: 13; font.weight: Font.DemiBold; color: "#ffffff"; style: Text.Raised; styleColor: "#90000000" }
            property string who
        }
    }
    Connections { target: Session
        function onReactionShown(emoji, sender) { if (root.children.length < 24) one.createObject(root, { text: emoji, who: sender }) } }
}
