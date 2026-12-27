import QtQuick
import SyncPlay

Column {
    Row { spacing: 16; bottomPadding: 12
        Logo { size: 46; anchors.verticalCenter: parent.verticalCenter }
        Column { anchors.verticalCenter: parent.verticalCenter
            Txt { text: "SyncPlay"; font.pixelSize: 22; font.weight: Font.Bold }
            Txt { text: qsTr("Version %1").arg(App.version); font.pixelSize: 15; color: Theme.ink2 } } }
    Line { visible: !!App.updateVersion; title: qsTr("Version %1 is out").arg(App.updateVersion); detail: App.updateBusy ? qsTr("Downloading, %1%").arg(Math.round(App.updateProgress * 100)) : qsTr("SyncPlay closes, updates itself and opens again")
           Btn { size: 42; kind: "primary"; symbol: "download"; text: qsTr("Update"); busy: App.updateBusy; onClicked: App.installUpdate() } }
    Toggle { title: qsTr("Look for updates"); detail: qsTr("Once when SyncPlay starts"); on: Settings.checkForUpdates; onFlipped: v => Settings.checkForUpdates = v }
    Line { title: qsTr("Check now"); Btn { size: 42; text: qsTr("Check"); onClicked: App.checkForUpdates() } }
    Toggle { title: qsTr("Offer SyncPlay for video files"); detail: qsTr("In Explorer's “Open with” list. Your default player stays as it is."); on: App.openWithRegistered; onFlipped: v => App.setOpenWithRegistered(v) }
    Toggle { title: qsTr("Write a log"); detail: qsTr("Helps to find a problem. It stays on this computer."); on: Settings.fileLogging; onFlipped: v => Settings.fileLogging = v }
    Line { title: qsTr("Log and crash files"); Btn { size: 42; symbol: "folder"; text: qsTr("Open folder"); onClicked: App.openLogFolder() } }
    Line { visible: App.ytDlpVersion !== undefined; title: qsTr("YouTube helper"); detail: App.ytDlpBusy ? qsTr("Updating") : App.ytDlpVersion ? qsTr("yt-dlp %1. If a site stops working, a newer one often helps.").arg(App.ytDlpVersion) : qsTr("yt-dlp is not installed. YouTube and other sites need it.")
           Btn { size: 42; symbol: "download"; text: App.ytDlpVersion ? qsTr("Update") : qsTr("Get it"); busy: !!App.ytDlpBusy; onClicked: App.updateYtDlp() } }
    Line { title: qsTr("Saved chats"); Btn { size: 42; text: qsTr("Delete them"); onClicked: { Session.chat.clearHistory(); App.toast(qsTr("Saved chats deleted")) } } }
    Line { title: qsTr("“Keep watching” list"); Btn { size: 42; text: qsTr("Clear"); onClicked: { Library.clear(); App.toast(qsTr("List cleared")) } } }
    Item { width: 1; height: 14 }
    Txt { text: qsTr("Created by Amirsalar Saberi rad"); font.pixelSize: 15 }
    Txt { text: "amirsrad.ir"; font.pixelSize: 15; topPadding: 4; color: Theme.accentInk; HoverHandler { cursorShape: Qt.PointingHandCursor } TapHandler { onTapped: App.openLink("https://amirsrad.ir") } Accessible.role: Accessible.Link; Accessible.name: text }
    Txt { width: parent.width; wrapMode: Text.WordWrap; topPadding: 10; font.pixelSize: 14; color: Theme.ink2; text: qsTr("© 2026 Amirsalar Saberi rad. All rights reserved.") }
}
