import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

Column {
    Head { text: qsTr("Theme"); topPadding: 0 }
    Grid {
        width: parent.width; columns: 3; spacing: 14
        Repeater {
            model: Theme.themes
            AbstractButton {
                id: card
                required property var modelData
                readonly property bool on: Settings.theme === modelData.id
                width: (parent.width - 28) / 3; height: 118; hoverEnabled: true; focusPolicy: Qt.TabFocus
                Accessible.role: Accessible.RadioButton; Accessible.name: modelData.name; Accessible.checked: on
                onClicked: Settings.theme = modelData.id
                background: Item { Focus { shown: card.visualFocus; radius: 17 } }
                contentItem: Item {
                    Rectangle {
                        id: pic
                        width: parent.width; height: 84; radius: 14; color: card.modelData.colors[0]
                        border.width: card.on ? 3 : 1; border.color: card.on ? Theme.accentInk : Theme.line
                        Rectangle { x: 12; y: 12; width: parent.width * .54; height: 42; radius: 6; color: "#1f5a6b"; gradient: Gradient { GradientStop { position: 0; color: "#143a4b" } GradientStop { position: 1; color: "#c9776c" } } }
                        Rectangle { x: parent.width * .54 + 20; y: 12; width: parent.width * .46 - 32; height: 60; radius: 6; color: card.modelData.colors[1] }
                        Rectangle { x: 12; y: 62; width: parent.width * .54; height: 6; radius: 3; color: card.modelData.colors[2] }
                    }
                    Txt { anchors { top: pic.bottom; topMargin: 7 } text: card.modelData.name; font.pixelSize: 15; font.weight: card.on ? Font.Bold : Font.Medium }
                }
            }
        }
    }
    Head { text: qsTr("Colour") }
    Toggle { line: false; title: qsTr("Follow the film"); detail: qsTr("Buttons and lines take their colour from the picture"); on: Settings.accentFromVideo; onFlipped: v => Settings.accentFromVideo = v }
    Line {
        title: qsTr("My own colour"); enabled: !Settings.accentFromVideo
        Repeater {
            model: ["", "#6fe0ea", "#ffb27d", "#ff7a9c", "#b6e3a1", "#b9a5ff", "#ffd23f"]
            AbstractButton {
                id: dot
                required property string modelData
                width: 30; height: 30; focusPolicy: Qt.TabFocus
                readonly property bool on: modelData ? Qt.colorEqual(Settings.accent, modelData) && Settings.accent.valid : !Settings.accent.valid
                Accessible.name: modelData || qsTr("The theme's own")
                onClicked: modelData ? Settings.accent = modelData : Settings.clearAccent()
                contentItem: null
                background: Rectangle { radius: 15; color: dot.modelData || Theme.t.accent; border.width: dot.on ? 3 : 0; border.color: Theme.ink
                    Txt { visible: !dot.modelData; anchors.centerIn: parent; text: "A"; font.pixelSize: 13; font.weight: Font.Bold; color: Theme.luminance(Qt.color(Theme.t.accent)) > .36 ? "#06181f" : "#ffffff" }
                    Focus { shown: dot.visualFocus; radius: 18 } }
            }
        }
        ColorDot { current: Settings.accent.valid ? Settings.accent : Theme.accent; on: Settings.accent.valid && !parent.children.some(c => c.modelData !== undefined && c.on); onPicked: c => Settings.accent = c }
    }
    Line { visible: Theme.blur; title: qsTr("Glass"); detail: qsTr("Clear to solid")
           Track { from: .3; to: .95; value: Settings.glassStrength; resetTo: .62; label: qsTr("Glass"); onMoved: Settings.glassStrength = value } }
    Line { title: qsTr("Size of everything")
           Pick { options: [.8, .9, 1, 1.1, 1.25, 1.5].map(v => ({ id: v, text: Math.round(v * 100) + "%" })); current: Settings.uiScale; onPicked: id => Settings.uiScale = id } }
    Toggle { title: qsTr("Less movement"); detail: qsTr("Turns animations off"); on: Settings.reduceMotion; onFlipped: v => Settings.reduceMotion = v }
    Head { text: qsTr("Chat") }
    Line { line: false; title: qsTr("While you watch"); detail: qsTr("C changes it while you watch")
           Pick { options: [{ id: "side", text: qsTr("Beside the film") }, { id: "float", text: qsTr("Small, in the control bar") }, { id: "hidden", text: qsTr("Hidden") }]; current: Settings.chatMode; onPicked: id => Settings.chatMode = id } }
    Line { title: qsTr("In full screen")
           Pick { options: [{ id: "same", text: qsTr("The same") }, { id: "side", text: qsTr("Beside the film") }, { id: "float", text: qsTr("Small, in the control bar") }, { id: "hidden", text: qsTr("Hidden") }]; current: Settings.chatModeFullscreen; onPicked: id => Settings.chatModeFullscreen = id } }
    Line { title: qsTr("Text size"); Track { from: 13; to: 24; stepSize: 1; value: Settings.chatTextSize; resetTo: 16; label: qsTr("Text size"); onMoved: Settings.chatTextSize = value } }
    Toggle { title: qsTr("Sound for new messages"); on: Settings.chatSound; onFlipped: v => Settings.chatSound = v }
    Toggle { title: qsTr("Show messages when the chat is hidden"); on: Settings.chatPopups; onFlipped: v => Settings.chatPopups = v }
    Toggle { title: qsTr("Show pictures people send"); on: Settings.loadChatImages; onFlipped: v => Settings.loadChatImages = v }
    Toggle { title: qsTr("Keep messages"); detail: qsTr("On this computer only, so the chat is still there next time"); on: Settings.keepChatHistory; onFlipped: v => Settings.keepChatHistory = v }
}
