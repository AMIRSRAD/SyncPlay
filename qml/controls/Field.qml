import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

// Labelled text box. `hint` below it can be a help line or, with `bad`, what is wrong.
Column {
    id: root
    property alias text: input.text
    property alias input: input
    property string label
    property string placeholder
    property string hint
    property bool bad: false
    property bool secret: false
    property real size: 16
    signal accepted; signal edited
    signal finished                      // once, after typing: Enter, leaving the box, or closing the page
    property bool changed: false
    function finish() { if (changed) { changed = false; finished() } }
    Component.onDestruction: finish()
    width: parent?.width ?? 300
    spacing: 8
    Txt { visible: root.label; text: root.label; font.pixelSize: 15; font.weight: Font.DemiBold }
    TextField {
        id: input
        width: parent.width; height: 54
        placeholderText: root.placeholder
        font.family: Theme.family; font.pixelSize: root.size; font.weight: root.size > 18 ? Font.Bold : Font.Normal
        color: Theme.ink; placeholderTextColor: Theme.ink3
        selectionColor: Theme.accent; selectedTextColor: Theme.accentText
        leftPadding: 18; rightPadding: root.secret ? 52 : 18; selectByMouse: true
        echoMode: root.secret && !eye.shown ? TextInput.Password : TextInput.Normal
        Accessible.name: root.label || root.placeholder
        onAccepted: { root.finish(); root.accepted() }
        onTextEdited: { root.changed = true; root.edited() }
        onEditingFinished: root.finish()
        background: Rectangle {
            radius: Theme.radiusM
            color: Theme.dark ? Theme.framed ? Theme.field : "#73030b10" : Theme.field
            border.width: input.activeFocus || root.bad ? 2 : Theme.borderWidth > 2 ? 3 : 1
            border.color: root.bad ? Theme.danger : input.activeFocus ? Theme.accentInk : Theme.borderWidth > 2 ? Theme.border : Theme.dark ? "#2effffff" : Theme.track
        }
        IconBtn { id: eye; property bool shown: false; visible: root.secret; anchors { right: parent.right; rightMargin: 5; verticalCenter: parent.verticalCenter }
                  name: shown ? "lock" : "search"; iconSize: 17; label: shown ? qsTr("Hide") : qsTr("Show"); onClicked: shown = !shown }
    }
    Txt { visible: root.hint; text: root.hint; width: parent.width; wrapMode: Text.WordWrap; font.pixelSize: 14; color: root.bad ? Theme.danger : Theme.ink2 }
}
