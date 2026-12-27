import QtQuick
import SyncPlay
import QtQuick.Controls.Basic

Popup {
    id: root
    signal picked(string emoji)
    width: 348; height: 300; padding: 0; margins: 12
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
    background: Glass { radius: 18; strength: Math.max(.86, Theme.panelAlpha); MouseArea { anchors.fill: parent } }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms(110) } }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms(80) } }
    readonly property var groups: [
        "😀😃😄😁😆😅🤣😂🙂😉😊😇🥰😍🤩😘😗😚😋😛😜🤪😝🤑🤗🤭🤫🤔🤐🤨😐😑😶😏😒🙄😬😌😔😪🤤😴😷🤒🤕🤢🤮🤧🥵🥶🥴😵🤯🤠🥳😎🤓🧐😕😟🙁😮😯😲😳🥺😦😧😨😰😥😢😭😱😖😣😞😓😩😫🥱😤😡😠🤬😈👿💀💩🤡👹👺👻👽👾🤖",
        "👍👎👌✌🤞🤟🤘🤙👈👉👆👇👋🤚🖐✋🖖👏🙌🤲🤝🙏✍💪🧠👀👁👄💋👶👧👦👩👨👵👴🤦🤷🙈🙉🙊💃🕺",
        "❤🧡💛💚💙💜🖤🤍💔❣💕💞💓💗💖💘💝💯💢💥💫💦💨💬💤🔥✨🌟⭐🎉🎊🎈🎁🏆🥇",
        "🍿🎬🎥📽🎞📺🎧🎤🎵🎶🎮🍕🍔🍟🌭🍩🍪🎂🍰🍫🍬🍭🍺🍻🥂🍷🍸🍹☕🍵🥤",
        "🐶🐱🐭🐹🐰🦊🐻🐼🐨🐯🦁🐮🐷🐸🐵🐔🐧🐦🦆🦉🐺🐴🦄🐝🦋🐢🐍🐙🐟🐬🐳🦈🌸🌹🌻🌈☀🌙⛅🌧❄🌊🚗🚢✈🚀⛵🏠⏰🚪"]
    // One by one, by hand: Array.from and spread cut every emoji into its two halves here.
    readonly property var every: {
        const s = root.groups.join(""), list = []
        for (let i = 0; i < s.length; ++i) {
            const c = s.charCodeAt(i), pair = c >= 0xd800 && c < 0xdc00
            list.push(s.substr(i, pair ? 2 : 1)); if (pair) ++i
        }
        return list
    }
    contentItem: GridView {
        id: grid
        clip: true; cellWidth: 42; cellHeight: 42; boundsBehavior: Flickable.StopAtBounds
        leftMargin: 6; topMargin: 8; bottomMargin: 8
        model: root.opened || root.visible ? root.every : []
        ScrollBar.vertical: Bar {}
        delegate: AbstractButton {
            id: b
            required property string modelData
            width: 42; height: 42; hoverEnabled: true; focusPolicy: Qt.TabFocus
            readonly property string glyph: modelData + (/[\u2600-\u27ff\u{1f570}-\u{1f590}\u{1f39e}\u{1f4fd}\u{1f327}\u{1f441}]/u.test(modelData) ? "\ufe0f" : "")
            Accessible.name: glyph
            onClicked: root.picked(glyph)
            contentItem: Emoji { text: b.glyph }
            background: Rectangle { radius: 10; color: b.hovered || b.visualFocus ? Theme.hover : "transparent" }
        }
    }
}
