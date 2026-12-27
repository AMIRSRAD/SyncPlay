import QtQuick
import SyncPlay

// A guest without the film, or with another version of it.
Column {
    id: root
    visible: !Session.isHost && ["missing", "different"].includes(Session.fileState)
    spacing: 10; topPadding: 10; bottomPadding: 6
    Txt { width: parent.width; wrapMode: Text.WordWrap; font.pixelSize: 15; color: Theme.ink2
          text: Session.fileState === "missing" ? qsTr("The host is playing “%1”. Open your copy, or watch theirs.").arg(Session.hostMediaTitle)
                                                : qsTr("Your file is not the same as the host's, so scenes may not line up.") }
    Row { spacing: 10
        Btn { visible: Session.canWatchHostFile; size: 44; kind: "primary"; symbol: "play"; text: qsTr("Watch theirs"); onClicked: Session.watchHostFile() }
        Btn { size: 44; symbol: "folder"; text: qsTr("Open my copy"); onClicked: App.pickMedia() } }
}
