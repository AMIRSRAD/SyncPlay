import QtQuick
import SyncPlay

Column {
    Head { text: qsTr("Playing"); topPadding: 0 }
    Toggle { line: false; title: qsTr("Continue where I stopped"); on: Settings.resumePlayback; onFlipped: v => Settings.resumePlayback = v }
    Toggle { title: qsTr("Play the next episode"); detail: qsTr("When a film ends, the next file in its folder starts"); on: Settings.autoNextInFolder; onFlipped: v => Settings.autoNextInFolder = v }
    Line { title: qsTr("Repeat"); Pick { options: [{ id: "off", text: qsTr("Off") }, { id: "one", text: qsTr("This film") }, { id: "all", text: qsTr("The whole list") }]; current: Settings.repeatMode; onPicked: id => Settings.repeatMode = id } }
    Line { title: qsTr("Arrow keys jump"); Pick { options: [3, 5, 10, 15, 30].map(v => ({ id: v, text: qsTr("%1 seconds").arg(v) })); current: Settings.seekStep; onPicked: id => Settings.seekStep = id } }
    Toggle { title: qsTr("Pictures on the timeline"); detail: qsTr("Shows the scene under the pointer"); on: Settings.seekPreviews; onFlipped: v => Settings.seekPreviews = v }
    Toggle { title: qsTr("Pause when minimised"); on: Settings.pauseWhenMinimised; onFlipped: v => Settings.pauseWhenMinimised = v }
    Toggle { title: qsTr("Stay on top of other windows"); on: Settings.keepOnTop; onFlipped: v => Settings.keepOnTop = v }
    Head { text: qsTr("Links and streams") }
    Line { line: false; title: qsTr("Quality"); detail: qsTr("For YouTube and other sites")
           Pick { options: [{ id: "best", text: qsTr("Best") }, { id: "2160", text: "4K" }, { id: "1440", text: "1440p" }, { id: "1080", text: "1080p" }, { id: "720", text: "720p" }, { id: "480", text: "480p" }, { id: "audio", text: qsTr("Sound only") }]
                  current: Settings.streamQuality; onPicked: id => Settings.streamQuality = id } }
    Toggle { title: qsTr("Use Windows' proxy"); detail: qsTr("For links, rooms and updates"); on: Settings.useSystemProxy; onFlipped: v => Settings.useSystemProxy = v }
    Head { text: qsTr("Pictures of the film") }
    Line { line: false; title: qsTr("Save them in"); detail: Settings.screenshotDir || qsTr("Pictures, SyncPlay")
           Btn { size: 42; text: qsTr("Change"); onClicked: App.pickScreenshotFolder() } }
}
