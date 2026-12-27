import QtQuick
import SyncPlay

// One button for the call: join, mute, unmute. Leaving is in the chat header and the room.
IconBtn {
    enabled: Voice.active || Voice.available
    name: Voice.active && Voice.muted ? "micOff" : "mic"
    active: Voice.active && !Voice.muted
    label: Voice.active ? (Voice.muted ? qsTr("Unmute") : qsTr("Mute yourself")) : Voice.someoneCalling ? qsTr("Join the call") : Voice.available ? qsTr("Talk") : Voice.why
    keys: Voice.active ? "V" : ""
    onClicked: Voice.active ? Voice.muted = !Voice.muted : Voice.start()
    Rectangle {                          // my voice is going out right now
        visible: Voice.active && Voice.talking
        anchors.centerIn: parent; width: Math.min(parent.width, parent.height) - 2; height: width; radius: width / 2
        color: "transparent"; border { width: 2; color: Theme.good }
    }
    Rectangle {                          // someone is waiting in the call
        visible: Voice.someoneCalling && !Voice.active
        x: parent.width - 14; y: 8; width: 9; height: 9; radius: 5; color: Theme.good
    }
}
