import QtQuick
import SyncPlay

Column {
    Head { text: qsTr("Look of subtitles"); topPadding: 0 }
    Rectangle {                          // how it will look
        width: parent.width; height: 110; radius: Theme.radiusM; clip: true
        gradient: Gradient { GradientStop { position: 0; color: "#1f5a6b" } GradientStop { position: 1; color: "#a8635c" } }
        Txt { anchors.centerIn: parent; text: qsTr("The boat is coming back"); color: Settings.subColor; opacity: Settings.subOpacity
              font.family: Settings.subFont || Theme.family; font.pixelSize: Math.min(56, Settings.subSize * .85); font.bold: Settings.subBold; font.italic: Settings.subItalic; font.letterSpacing: Settings.subSpacing
              style: Settings.subBorder > 0 ? Text.Outline : Text.Raised; styleColor: "#d0000000" }
    }
    Item { width: 1; height: 8 }
    Line { line: false; title: qsTr("Size"); Track { from: 16; to: 80; value: Settings.subSize; resetTo: 36; label: qsTr("Size"); onMoved: Settings.subSize = value } }
    Line { title: qsTr("Font"); Pick { options: [{ id: "", text: qsTr("Standard") }].concat(["Vazirmatn", "Segoe UI", "Arial", "Tahoma", "Verdana", "Georgia", "Trebuchet MS"].map(f => ({ id: f, text: f }))); current: Settings.subFont; onPicked: id => Settings.subFont = id } }
    Line { title: qsTr("Colour")
           Repeater { model: ["#ffffff", "#ffe97a", "#9be7ff", "#b9f6a5", "#ffc1a6"]
               Rectangle { required property string modelData; width: 30; height: 30; radius: 15; color: modelData; border.width: Qt.colorEqual(Settings.subColor, modelData) ? 3 : 1; border.color: Qt.colorEqual(Settings.subColor, modelData) ? Theme.accentInk : Theme.line
                           TapHandler { onTapped: Settings.subColor = parent.modelData } HoverHandler { cursorShape: Qt.PointingHandCursor } } }
           ColorDot { current: Settings.subColor; on: !["#ffffff", "#ffe97a", "#9be7ff", "#b9f6a5", "#ffc1a6"].some(c => Qt.colorEqual(Settings.subColor, c)); onPicked: c => Settings.subColor = c } }
    Line { title: qsTr("Strength"); Track { from: .2; to: 1; value: Settings.subOpacity; resetTo: 1; label: qsTr("Strength"); onMoved: Settings.subOpacity = value } }
    Line { title: qsTr("Outline"); Track { from: 0; to: 8; value: Settings.subBorder; resetTo: 2; label: qsTr("Outline"); onMoved: Settings.subBorder = value } }
    Line { title: qsTr("Shadow"); Track { from: 0; to: 6; value: Settings.subShadow; resetTo: 1; label: qsTr("Shadow"); onMoved: Settings.subShadow = value } }
    Line { title: qsTr("Letter spacing"); Track { from: -2; to: 8; value: Settings.subSpacing; resetTo: 0; label: qsTr("Letter spacing"); onMoved: Settings.subSpacing = value } }
    Line { title: qsTr("Height on the screen"); Track { from: 0; to: 100; value: 100 - Settings.subPosition; resetTo: 10; label: qsTr("Height on the screen"); onMoved: Settings.subPosition = 100 - value } }
    Line { title: qsTr("Side"); Segments { width: 270; size: 44; options: [{ id: "0", text: qsTr("Left") }, { id: "1", text: qsTr("Middle") }, { id: "2", text: qsTr("Right") }]; current: String(Settings.subAlignX); onPicked: id => Settings.subAlignX = Number(id) } }
    Toggle { title: qsTr("Bold"); on: Settings.subBold; onFlipped: v => Settings.subBold = v }
    Toggle { title: qsTr("Slanted"); on: Settings.subItalic; onFlipped: v => Settings.subItalic = v }
    Toggle { title: qsTr("Use my look for styled subtitles too"); detail: qsTr("Some films bring their own fonts and places"); on: Settings.subOverrideStyle; onFlipped: v => Settings.subOverrideStyle = v }
    Btn { size: 42; text: qsTr("Back to the standard look"); onClicked: Settings.resetSubtitleStyle() }
    Head { text: qsTr("Finding subtitles online") }
    Txt { width: parent.width; wrapMode: Text.WordWrap; font.pixelSize: 14; color: Theme.ink2; bottomPadding: 12; text: qsTr("SyncPlay searches OpenSubtitles.com with your own free key.") }
    Field { label: qsTr("Key"); secret: true; text: Settings.openSubsApiKey; onEdited: Settings.openSubsApiKey = text.trim() }
    Item { width: 1; height: 14 }
    Field { label: qsTr("Languages"); placeholder: "en, fa"; hint: qsTr("Short codes with commas between them"); text: Settings.openSubsLanguages; onFinished: Settings.openSubsLanguages = text.trim() }
    Item { width: 1; height: 14 }
    Btn { size: 42; symbol: "globe"; text: qsTr("Get a free key"); onClicked: App.openLink("https://www.opensubtitles.com/consumers") }
}
