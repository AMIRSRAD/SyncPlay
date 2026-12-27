import QtQuick
import SyncPlay

// 3, 2, 1 on every screen at the same moment.
Item {
    id: root
    visible: Session.countdown > 0
    Rectangle { anchors.fill: parent; color: "#66040c12" }
    Txt {
        id: number
        anchors.centerIn: parent
        text: Session.countdown || ""
        color: "#ffffff"; font.pixelSize: Math.min(260, root.height * .4); font.family: Theme.display; font.weight: Theme.displayWeight
        onTextChanged: if (Session.countdown > 0) pop.restart()
        ParallelAnimation { id: pop
            NumberAnimation { target: number; property: "scale"; from: 1.35; to: 1; duration: Theme.ms(420); easing.type: Easing.OutCubic }
            NumberAnimation { target: number; property: "opacity"; from: 0; to: 1; duration: Theme.ms(160) } }
    }
}
