import QtQuick
import SyncPlay

Column {
    id: root
    component Amount: Line {
        id: amount
        property string key
        property real low: -100
        property real high: 100
        property real home: 0
        Txt { text: Math.round(Settings[amount.key]); color: Theme.ink2; font.pixelSize: 14; width: 36; horizontalAlignment: Text.AlignRight; anchors.verticalCenter: parent.verticalCenter }
        Track { from: amount.low; to: amount.high; value: Settings[amount.key]; resetTo: amount.home; label: amount.title; onMoved: Settings[amount.key] = value }
    }
    Head { text: qsTr("Quality"); topPadding: 0 }
    Line { line: false; title: qsTr("Picture quality"); detail: qsTr("Automatic picks what this computer can keep up with")
           Pick { options: [{ id: "auto", text: qsTr("Automatic") }, { id: "high", text: qsTr("Best picture") }, { id: "fast", text: qsTr("Save power") }]; current: Settings.videoQuality; onPicked: id => Settings.videoQuality = id } }
    Toggle { title: qsTr("Use the graphics card to decode"); detail: qsTr("Turn off only if the picture looks broken"); on: Settings.hardwareDecoding; onFlipped: v => Settings.hardwareDecoding = v }
    Head { text: qsTr("Colours") }
    Amount { line: false; title: qsTr("Brightness"); key: "brightness" }
    Amount { title: qsTr("Contrast"); key: "contrast" }
    Amount { title: qsTr("Colour strength"); key: "saturation" }
    Amount { title: qsTr("Gamma"); key: "gamma" }
    Amount { title: qsTr("Hue"); key: "hue" }
    Head { text: qsTr("HDR films") }
    Line { line: false; title: qsTr("How bright scenes are shown")
           Pick { options: [{ id: "auto", text: qsTr("Automatic") }, { id: "spline", text: "Spline" }, { id: "bt.2446a", text: "BT.2446a" }, { id: "hable", text: "Hable" }, { id: "mobius", text: "Mobius" }, { id: "reinhard", text: "Reinhard" }, { id: "bt.2390", text: "BT.2390" }, { id: "gamma", text: "Gamma" }, { id: "linear", text: "Linear" }, { id: "clip", text: qsTr("Cut off") }]
                  current: Settings.toneMapping; onPicked: id => Settings.toneMapping = id } }
    Line { visible: ["mobius", "reinhard", "gamma", "linear", "bt.2390", "spline"].includes(Settings.toneMapping); title: qsTr("Fine tuning"); detail: Settings.toneMappingParam > 0 ? Settings.toneMappingParam.toFixed(2) : qsTr("Standard")
           Track { from: 0; to: 1; value: Settings.toneMappingParam; resetTo: 0; label: qsTr("Fine tuning"); onMoved: Settings.toneMappingParam = value } }
    Line { title: qsTr("Screen brightness"); detail: Settings.targetPeak > 0 ? Math.round(Settings.targetPeak) + " nits" : qsTr("Automatic")
           Track { from: 0; to: 2000; stepSize: 10; value: Settings.targetPeak; resetTo: 0; label: qsTr("Screen brightness"); onMoved: Settings.targetPeak = value < 80 ? 0 : value } }
    Head { text: qsTr("Shaders") }
    Txt { width: parent.width; wrapMode: Text.WordWrap; font.pixelSize: 14; color: Theme.ink2; bottomPadding: 8; text: qsTr("Extra picture filters made for mpv (.glsl files).") }
    Repeater {
        model: Settings.shaders
        Line { required property string modelData; required property int index
               title: modelData.split(/[\\/]/).pop()
               IconBtn { name: "close"; iconSize: 15; label: qsTr("Remove"); onClicked: Settings.shaders = Settings.shaders.filter((s, i) => i !== index) } }
    }
    Row { spacing: 10; topPadding: 8
        Btn { size: 42; symbol: "plus"; text: qsTr("Add a shader"); onClicked: App.pickShader() }
        Btn { size: 42; text: qsTr("Reset the picture"); onClicked: { Settings.resetPicture(); App.toast(qsTr("Picture is back to normal")) } } }
}
