import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

ListView {
    id: root
    signal reply(string id, string who, string text)
    // Stay at the newest message unless the reader scrolled up. Remembered, not measured
    // after new text arrived (that measurement is always wrong).
    property bool follow: true
    property int missed: 0
    clip: true
    model: Session.chat
    topMargin: 16; bottomMargin: 8
    spacing: 0
    cacheBuffer: 1200
    boundsBehavior: Flickable.StopAtBounds
    reuseItems: false
    delegate: ChatMessage { id: message; width: root.width; onShowMessage: id => root.reveal(id); onHoveredChanged: if (hovered && !note && !picker.opened) acts.target = message }

    function toEnd() { follow = true; missed = 0; positionViewAtEnd(); Session.chat.markRead() }
    function reveal(id) {
        const i = Session.chat.indexOf(id)
        if (i < 0) return
        positionViewAtIndex(i, ListView.Center); settled()
        const it = itemAtIndex(i); if (it) it.flash()
    }
    // The reader stopped somewhere: at the end new messages scroll in again and count as read.
    function settled() { follow = atYEnd; if (atYEnd) { missed = 0; if (visible && Application.active) Session.chat.markRead() } }
    onMovementEnded: settled()
    onContentHeightChanged: if (follow) Qt.callLater(positionViewAtEnd)
    onHeightChanged: if (follow) Qt.callLater(positionViewAtEnd)
    onVisibleChanged: if (visible && follow) toEnd()
    Component.onCompleted: positionViewAtEnd()
    Connections {
        target: Session.chat
        function onMessageArrived(row) { if (!root.follow) root.missed++; else if (root.visible && Application.active) Session.chat.markRead() }
        function onMessageAdded(row) { if (Session.chat.at(row).isSelf) root.toEnd() }
    }
    // React, reply, copy: one bar for the whole list, floating at the edge of the message under the pointer.
    Rectangle {
        id: acts
        property ChatMessage target: null
        readonly property rect at: target ? target.bubbleRect : Qt.rect(0, 0, 0, 0)
        parent: root.contentItem
        z: 5
        visible: !!target && (target.hovered || over.hovered || picker.opened)
        width: buttons.width + 6; height: 34; radius: 11
        color: Theme.framed ? Theme.panel : "#f01b2a33"
        border.width: 1; border.color: Theme.line
        x: Math.max(8, Math.min(root.width - width - 12, target?.isSelf ? at.x - width - 4 : at.x + at.width - 18))
        y: Math.max(root.contentY + 2, (target?.y ?? 0) + at.y - (target?.isSelf ? -2 : 24))
        HoverHandler { id: over }
        Row {
            id: buttons
            x: 3; y: 3
            IconBtn { id: add; size: 28; iconSize: 16; name: "smile"; label: qsTr("React"); ink: Theme.ink2; onClicked: picker.open() }
            IconBtn { size: 28; iconSize: 16; name: "reply"; label: qsTr("Reply"); ink: Theme.ink2; onClicked: root.reply(acts.target.msgId, acts.target.sender, acts.target.text) }
            IconBtn { visible: !acts.target?.media; size: 28; iconSize: 15; name: "copy"; label: qsTr("Copy"); ink: Theme.ink2; onClicked: App.copyText(acts.target.text) }
        }
        EmojiPicker { id: picker; parent: add; y: -height - 8; x: -60; onPicked: e => { if (acts.target) Session.chat.toggleReaction(acts.target.msgId, e); close() } }
    }
    add: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms(180) } }
    ScrollBar.vertical: Bar { onPressedChanged: if (pressed) root.follow = false; else root.settled() }

    Btn {
        parent: root
        anchors { bottom: parent.bottom; bottomMargin: 10; horizontalCenter: parent.horizontalCenter }
        visible: !root.follow && !root.atYEnd
        size: 38; symbol: "down"; kind: root.missed ? "primary" : "secondary"
        text: root.missed ? qsTr("%n new", "", root.missed) : qsTr("Newest")
        onClicked: root.toEnd()
    }
}
