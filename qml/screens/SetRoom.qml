import QtQuick
import SyncPlay

Column {
    Head { text: qsTr("You"); topPadding: 0 }
    Field { label: qsTr("Your name"); placeholder: qsTr("What friends will see"); text: Settings.nickname; onFinished: Settings.nickname = text.trim() }
    Head { text: qsTr("Rooms you open") }
    Toggle { line: false; title: qsTr("Keep the same code"); detail: qsTr("Friends can always join with it, wherever they are. It changes when you ask for a new one or remove somebody."); on: Settings.keepCode; onFlipped: v => Settings.keepCode = v }
    Toggle { title: qsTr("Everyone can control"); detail: qsTr("Guests can pause, skip and change speed"); on: Settings.guestsCanControl; onFlipped: v => Settings.guestsCanControl = v }
    Toggle { title: qsTr("Wait for everyone"); detail: qsTr("Pause while somebody's film is loading"); on: Settings.waitForEveryone; onFlipped: v => Settings.waitForEveryone = v }
    Toggle { title: qsTr("Friends without the film can watch mine"); detail: qsTr("It is sent from this computer while you play it"); on: Settings.letGuestsStreamFile; onFlipped: v => Settings.letGuestsStreamFile = v }
    Toggle { title: qsTr("Friends on other networks"); detail: qsTr("Finds a direct way through both routers. Public meeting servers help with the introduction; they see random numbers and your internet address, never the code, the film or the chat."); on: Settings.internetRooms; onFlipped: v => Settings.internetRooms = v }
    Toggle { title: qsTr("Show my room on this network"); detail: qsTr("Others nearby see it and can ask to join"); on: Settings.announceOnLan; onFlipped: v => Settings.announceOnLan = v }
    Item { width: 1; height: 10 }
    Field { label: qsTr("Password for this network"); secret: true; placeholder: qsTr("None"); text: Settings.roomPassword; hint: qsTr("Works besides the code, from the next room you open. Friends on other networks need the code."); onEdited: Settings.roomPassword = text.trim() }
    Head { text: qsTr("Connection") }
    Line { line: false; title: qsTr("Network adapter"); detail: qsTr("Automatic is right for nearly everyone")
           Pick { options: [{ id: "", text: qsTr("Automatic") }].concat(Session.networkInterfaces.map(n => ({ id: n.name, text: n.name + "  " + n.address }))); current: Settings.networkInterface; onPicked: id => Settings.networkInterface = id } }
    Line { title: qsTr("Port"); detail: qsTr("Used the next time you open a room")
           Field { width: 120; text: Settings.port; input.validator: IntValidator { bottom: 1024; top: 65535 } onFinished: if (input.acceptableInput) Settings.port = Number(text) } }
}
