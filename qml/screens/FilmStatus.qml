import QtQuick
import SyncPlay
import QtQuick.Window

// One line at the top of the film: what is happening, or who just did what.
Item {
    id: root
    readonly property Main win: Window.window as Main
    property string brief                // shown for a moment: "Sara paused"
    readonly property string waitingFor: {
        const n = []
        for (let i = 0; i < people.count; ++i) { const p = people.itemAt(i); if (p && p.buffering && !p.isSelf) n.push(p.name) }
        return n.length === 1 ? qsTr("%1 is loading").arg(n[0]) : n.length > 1 ? qsTr("%n people are loading", "", n.length) : ""
    }
    readonly property bool stuck: Player.gaveUp ?? false
    readonly property string lasting: stuck ? qsTr("The stream stopped. Press play to try again.")
        : Player.recovering ? qsTr("The stream dropped. Getting it back.")
        : Player.loading ? qsTr("Opening") : Player.buffering ? (Player.isStream ? qsTr("Loading, %1%. Your internet is slower than this stream.").arg(Player.bufferPercent) : qsTr("Loading, %1%").arg(Player.bufferPercent))
        : Session.state === "reconnecting" ? qsTr("Connection lost. Getting you back in.") : Session.active ? waitingFor : ""
    readonly property string text: brief || lasting
    Repeater { id: people; model: Session.peers; Item { required property string name; required property bool isSelf; required property bool buffering } }
    width: 1; height: 1
    function say(t) { brief = t; clear.restart() }
    Timer { id: clear; interval: 2200; onTriggered: root.brief = "" }
    Connections { target: Session; function onRemoteAction(who, what) { root.say(what.startsWith(who) ? what : who + " " + what) } }
    Connections { target: Player; function onOsd(words) { root.say(words) } }
    Glass {
        visible: opacity > 0 && root.win.playerOpen
        opacity: root.text ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms(180) } }
        x: -width / 2; radius: Theme.radiusM
        width: row.width + 40; height: 46; strength: Math.max(.7, Theme.panelAlpha)
        Behavior on width { NumberAnimation { duration: Theme.ms(150); easing.type: Easing.OutCubic } }
        Accessible.role: Accessible.StatusBar; Accessible.name: root.text
        Row {
            id: row
            x: 20; anchors.verticalCenter: parent.verticalCenter; spacing: 12
            Icon { visible: !root.brief && root.stuck; name: "warn"; size: 18; color: Theme.warn; anchors.verticalCenter: parent.verticalCenter }
            Spinner { visible: !root.brief && root.lasting && !root.stuck; size: 18; anchors.verticalCenter: parent.verticalCenter }
            Txt { id: words; property string kept; text: root.text || kept; onTextChanged: if (root.text) kept = root.text; font.weight: Font.DemiBold; anchors.verticalCenter: parent.verticalCenter }
        }
    }
}
