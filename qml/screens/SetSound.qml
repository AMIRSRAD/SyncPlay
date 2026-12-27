import QtQuick
import SyncPlay

Column {
    Head { text: qsTr("Sound"); topPadding: 0 }
    Line { line: false; title: qsTr("Play through")
           Pick { width: 290; options: Player.audioDevices.map(d => ({ id: d.name, text: d.label })); current: Settings.audioDevice; onPicked: id => Settings.audioDevice = id } }
    Line { title: qsTr("Volume"); detail: Settings.volume > 100 ? qsTr("Above 100% can distort") : ""
           Txt { text: Math.round(Settings.volume) + "%"; color: Theme.ink2; font.pixelSize: 14; anchors.verticalCenter: parent.verticalCenter }
           Track { to: 130; value: Settings.volume; resetTo: 80; label: qsTr("Volume"); onMoved: Settings.volume = value } }
    Toggle { title: qsTr("Even out loud and quiet"); detail: qsTr("Makes quiet talk easier to hear at night"); on: Settings.normalizeAudio; onFlipped: v => Settings.normalizeAudio = v }
    Line { title: qsTr("Delay"); detail: qsTr("For this film, when lips and sound do not match"); enabled: Player.hasMedia
           IconBtn { name: "minimise"; label: qsTr("Earlier"); onClicked: Player.audioDelay -= .05 }
           Txt { text: (Player.audioDelay > 0 ? "+" : "") + Player.audioDelay.toFixed(2) + " s"; anchors.verticalCenter: parent.verticalCenter; font.features: ({tnum: 1}); width: 64; horizontalAlignment: Text.AlignHCenter }
           IconBtn { name: "plus"; label: qsTr("Later"); onClicked: Player.audioDelay += .05 } }
}
