import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Tap to send it flying over everyone's film.
Row {
    id: root
    readonly property var set: ["❤️", "👍", "😂", "😮", "😭", "🔥"]
    property real glyph: 23
    Repeater {
        model: root.set
        AbstractButton {
            id: b
            required property string modelData
            width: root.width / root.set.length; height: 44
            focusPolicy: Qt.TabFocus; hoverEnabled: true
            Accessible.name: qsTr("React with %1").arg(modelData)
            onClicked: Session.react(modelData)
            contentItem: Emoji { text: b.modelData; size: root.glyph
                               zoom: b.down ? .8 : b.hovered ? 1.25 : 1
                               Behavior on zoom { NumberAnimation { duration: Theme.ms(130); easing.type: Easing.OutBack } } }
            background: Item { Focus { shown: b.visualFocus; radius: 10 } }
        }
    }
}
