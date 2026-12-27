import QtQuick
import SyncPlay

Column {
    Component.onCompleted: Voice.testing = !App.testMode
    Component.onDestruction: Voice.testing = false
    Head { text: qsTr("Microphone"); topPadding: 0 }
    Line { line: false; title: qsTr("Device")
           Pick { width: 290; options: [{ id: "", text: qsTr("Windows default") }].concat(Voice.microphones.map(m => ({ id: m.id, text: m.label }))); current: Settings.microphone; onPicked: id => Settings.microphone = id } }
    Line { title: qsTr("Test"); detail: qsTr("Say something. The bar should move.")
           Rectangle { width: 230; height: 10; radius: 5; color: Theme.track; anchors.verticalCenter: parent.verticalCenter
                       Rectangle { height: 10; radius: 5; color: Voice.level > Settings.voiceThreshold ? Theme.trackOn : Theme.ink3; width: parent.width * Math.min(1, Voice.level); Behavior on width { NumberAnimation { duration: 60 } } }
                       Rectangle { visible: Settings.voiceThreshold > 0; x: parent.width * Settings.voiceThreshold; y: -4; width: 3; height: 18; radius: 2; color: Theme.ink } } }
    Txt { visible: !!Voice.problem; width: parent.width; bottomPadding: 12; text: Voice.problem; wrapMode: Text.WordWrap; font.pixelSize: 15; color: Theme.warn }
    Line { title: qsTr("Quiet limit"); detail: qsTr("Softer sounds are not sent. Zero means automatic."); Track { from: 0; to: .6; value: Settings.voiceThreshold; resetTo: 0; label: qsTr("Quiet limit"); onMoved: Settings.voiceThreshold = value } }
    Toggle { title: qsTr("Remove background noise"); on: Settings.noiseSuppression; onFlipped: v => Settings.noiseSuppression = v }
    Toggle { title: qsTr("Remove echo"); detail: qsTr("So friends do not hear the film or themselves from your speakers"); on: Settings.echoCancellation; onFlipped: v => Settings.echoCancellation = v }
    Toggle { title: qsTr("Push to talk"); detail: qsTr("Your microphone is on only while you hold B"); on: Settings.pushToTalk; onFlipped: v => Settings.pushToTalk = v }
    Head { text: qsTr("Friends' voices") }
    Line { line: false; title: qsTr("Volume"); Track { from: 0; to: 100; value: Settings.voiceVolume; resetTo: 70; label: qsTr("Volume"); onMoved: Settings.voiceVolume = value } }
    Toggle { title: qsTr("Lower the film while someone talks"); on: Settings.duckFilmWhenTalking; onFlipped: v => Settings.duckFilmWhenTalking = v }
}
