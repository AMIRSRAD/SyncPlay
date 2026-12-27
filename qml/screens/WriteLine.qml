import QtQuick
import SyncPlay

// The thin line between a panel and the place to write in it. Lights up while somebody writes.
Rectangle {
    property bool on: false
    height: 1
    color: on ? Theme.accentInk : Theme.line; opacity: on ? .7 : 1
    Behavior on color { ColorAnimation { duration: Theme.ms(140) } }
}
