import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// On/off row with a title and one line of explanation.
AbstractButton {
    id: root
    property string title
    property string detail
    property bool on: false
    property bool line: true
    signal flipped(bool on)
    width: parent?.width ?? 400
    implicitHeight: Math.max(56, words.implicitHeight + 24)
    focusPolicy: Qt.TabFocus; hoverEnabled: true
    Accessible.role: Accessible.CheckBox; Accessible.name: title; Accessible.checked: on; Accessible.description: detail
    opacity: enabled ? 1 : .5
    onClicked: flipped(!on)
    contentItem: Item {
        Rectangle { visible: root.line; width: parent.width; height: 1; color: Theme.line }
        Column {
            id: words
            anchors { left: parent.left; right: knob.left; rightMargin: 18; verticalCenter: parent.verticalCenter }
            spacing: 1
            Txt { text: root.title; font.weight: Font.DemiBold; width: parent.width }
            Txt { visible: root.detail; text: root.detail; font.pixelSize: 14; color: Theme.ink2; width: parent.width; wrapMode: Text.WordWrap }
        }
        Rectangle {
            id: knob
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            width: 52; height: 30; radius: 15
            color: root.on ? Theme.switchOn : Theme.track
            border.width: Theme.borderWidth > 2 ? 3 : 0; border.color: Theme.border
            Behavior on color { ColorAnimation { duration: Theme.ms(150) } }
            Rectangle {
                y: 4; width: 22; height: 22; radius: 11
                x: root.on ? parent.width - width - 4 : 4
                color: root.on && Theme.luminance(Theme.trackOn) > .7 ? "#111111" : "#ffffff"
                Behavior on x { NumberAnimation { duration: Theme.ms(160); easing.type: Easing.OutCubic } }
            }
            Focus { shown: root.visualFocus; radius: 18 }
        }
    }
    background: null
}
