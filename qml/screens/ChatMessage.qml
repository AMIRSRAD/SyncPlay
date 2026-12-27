import QtQuick
import SyncPlay
import QtQuick.Controls.Basic
import QtQuick.Effects
import QtQuick.Window

Item {
    id: root
    required property string msgId
    required property string kind
    required property var model
    required property int index
    readonly property bool firstNew: index > 0 && index === (Session.chat.firstUnread ?? -1)
    readonly property real above: firstNew ? 34 : 0
    readonly property string sender: model.sender ?? ""
    readonly property string text: model.text ?? ""
    readonly property bool isSelf: model.isSelf ?? false
    readonly property bool first: model.firstOfGroup ?? true
    readonly property bool note: kind === "system" || kind === "day"
    readonly property real filmTime: model.filmTime ?? -1
    readonly property var reactions: model.reactions ?? []
    readonly property bool media: kind === "file" || kind === "image"
    readonly property bool bubbled: isSelf || Theme.other.a > 0
    readonly property bool big: (model.bigEmoji ?? false) && !model.replyText
    readonly property bool waiting: kind === "text" && model.fileState === "waiting"    // written while offline
    readonly property bool hovered: hover.hovered
    readonly property rect bubbleRect: Qt.rect(body.x + bubble.x, body.y + bubble.y, bubble.width, bubble.height)
    signal showMessage(string id)

    height: above + (note ? line.height + 18 : body.height + (first ? 14 : 4))
    function flash() { glow.restart() }

    Rectangle { anchors { fill: parent; leftMargin: 8; rightMargin: 8 } radius: 12; color: Theme.accent; opacity: 0
                SequentialAnimation on opacity { id: glow; running: false; NumberAnimation { to: .25; duration: 150 } PauseAnimation { duration: 500 } NumberAnimation { to: 0; duration: 500 } } }

    Item {                               // everything below arrived while you were not looking
        visible: root.firstNew; y: 12; height: 18; anchors { left: parent.left; right: parent.right; leftMargin: 18; rightMargin: 18 }
        Rectangle { anchors { left: parent.left; right: fresh.left; rightMargin: 10; verticalCenter: parent.verticalCenter } height: 1; color: Theme.accentInk; opacity: .5 }
        Txt { id: fresh; anchors.centerIn: parent; text: qsTr("New"); font.pixelSize: 13; font.weight: Font.Bold; color: Theme.accentInk }
        Rectangle { anchors { left: fresh.right; leftMargin: 10; right: parent.right; verticalCenter: parent.verticalCenter } height: 1; color: Theme.accentInk; opacity: .5 }
    }
    Txt { id: line; visible: root.note; width: parent.width - 48; x: 24; y: root.above + 9; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignHCenter
          text: root.text; font.pixelSize: 13; font.weight: root.kind === "day" ? Font.DemiBold : Font.Normal; color: Theme.chatInk2 }

    HoverHandler { id: hover; enabled: !root.note }
    Avatar { visible: !root.note && !root.isSelf && root.first; x: 18; y: root.above + 14; size: 34; initial: root.sender.charAt(0).toUpperCase(); color: root.model.color ?? "#9fb4bd" }

    Column {
        id: body
        visible: !root.note
        x: root.isSelf ? parent.width - width - 18 : 62
        y: root.above + (root.first ? 12 : 2)
        width: root.width - 62 - 18
        spacing: 4
        Row {
            visible: root.first
            spacing: 8
            layoutDirection: root.isSelf ? Qt.RightToLeft : Qt.LeftToRight
            width: parent.width
            Txt { visible: !root.isSelf; text: root.sender; font.pixelSize: 15; font.weight: Font.Bold
                  color: Theme.dark ? root.model.color ?? Theme.chatInk : Theme.chatInk; width: Math.min(implicitWidth, body.width - 80) }
            Txt { text: root.filmTime >= 0 ? App.time(root.filmTime) : root.model.time ?? ""; font.pixelSize: 13; color: Theme.chatInk2; font.features: ({tnum: 1})
                  anchors.baseline: undefined
                  HoverHandler { id: th } Tip { shown: th.hovered; text: root.model.time ?? "" } }
        }

        Item {
            id: bubble
            opacity: root.waiting ? .55 : 1
            readonly property real pad: root.bubbled && !root.big && root.kind !== "image" ? 13 : 0
            x: root.isSelf ? body.width - width : 0
            width: root.media ? mediaBox.width + 2 * pad : Math.min(body.width, Math.max(words.implicitWidth, quote.visible ? quote.implicitWidth : 0) + 2 * pad)
            height: stack.height + (pad ? 18 : 2)
            Rectangle {
                anchors.fill: parent
                visible: bubble.pad > 0
                color: root.isSelf ? Theme.self : Theme.other
                radius: Math.min(16, Theme.radius)
                bottomRightRadius: root.isSelf ? 5 : radius
                topLeftRadius: root.isSelf ? radius : 5
            }
            Column {
                id: stack
                x: bubble.pad; y: bubble.pad ? 9 : 1; width: bubble.width - 2 * bubble.pad; spacing: 6
                AbstractButton {         // what this answers
                    id: quote
                    visible: !!root.model.replyText
                    width: parent.width; implicitWidth: q.implicitWidth + 24; height: visible ? 32 : 0
                    Accessible.name: qsTr("Show the message this answers")
                    onClicked: root.showMessage(root.model.replyId)
                    contentItem: Txt { id: q; leftPadding: 12; rightPadding: 12; font.pixelSize: 14
                                       text: (root.model.replySender ?? "") + ": " + (root.model.replyText ?? "")
                                       color: root.isSelf ? Theme.selfInk : Theme.otherInk; opacity: .78 }
                    background: Rectangle { radius: 9; color: root.isSelf ? Qt.rgba(0, 0, 0, .12) : Theme.framed ? Theme.line : Qt.rgba(1, 1, 1, .09) }
                }
                Loader { id: mediaBox; active: root.media; visible: active; width: root.kind === "image" ? item?.implicitWidth ?? 0 : body.width - 2 * bubble.pad; height: item?.implicitHeight ?? 0
                         sourceComponent: root.kind === "image" ? picture : fileCard }
                TextEdit {               // selectable, so people can copy part of a message
                    id: words
                    visible: !root.media || root.text
                    width: parent.width
                    readOnly: true; selectByMouse: true; activeFocusOnPress: true
                    textFormat: TextEdit.RichText
                    wrapMode: TextEdit.Wrap
                    font.family: Theme.family; font.pixelSize: root.big ? 40 : Settings.chatTextSize
                    color: root.isSelf ? Theme.selfInk : Theme.otherInk
                    selectionColor: Theme.ink; selectedTextColor: Theme.bg
                    horizontalAlignment: root.model.rightToLeft ? TextEdit.AlignRight : TextEdit.AlignLeft
                    readonly property color chipInk: root.isSelf ? Theme.self : Theme.accentText
                    // Film times sit on small rounded buttons drawn behind the words.
                    property var chips: []
                    function placeChips() {
                        const plain = getText(0, length), found = [], re = /\u00a0▸\u00a0[\d:]+\u00a0/g
                        for (let m; (m = re.exec(plain));) {
                            const a = positionToRectangle(m.index), b = positionToRectangle(m.index + m[0].length)
                            if (Math.abs(a.y - b.y) < 2) found.push(Qt.rect(Math.min(a.x, b.x), a.y, Math.abs(b.x - a.x), a.height))
                        }
                        chips = found
                    }
                    onTextChanged: Qt.callLater(placeChips)
                    onContentSizeChanged: Qt.callLater(placeChips)
                    onWidthChanged: Qt.callLater(placeChips)
                    Repeater { model: words.chips; Rectangle { required property rect modelData; z: -1; x: modelData.x; y: modelData.y - 1; width: modelData.width; height: modelData.height + 2; radius: Math.min(7, Theme.radiusS)
                                                               color: root.isSelf ? Theme.selfInk : Theme.accent } }
                    readonly property string linkInk: root.isSelf ? Theme.selfInk : Theme.accentInk
                    text: `<div style="line-height:118%">` + (root.model.richText ?? "")
                          .replace(/<a href="t:(\d+)">([^<]*)<\/a>/g, (m, t, w) => `<a href="t:${t}" style="text-decoration:none;font-weight:700;color:${chipInk}">&nbsp;▸&nbsp;${w}&nbsp;</a>`)
                          .replace(/<a href="http/g, `<a style="color:${linkInk}" href="http`) + "</div>"
                    onLinkActivated: url => url.startsWith("t:") ? Control.seek(Number(url.slice(2))) : (root.Window.window as Main).links.follow(url)
                    HoverHandler { cursorShape: words.hoveredLink ? Qt.PointingHandCursor : Qt.IBeamCursor }
                    Tip { shown: words.hoveredLink !== ""; text: words.hoveredLink.startsWith("t:") ? qsTr("Jump there") : words.hoveredLink }
                }
            }
        }
        Row {                            // reactions
            id: tail
            x: root.isSelf ? body.width - width : 0
            spacing: 4
            visible: root.reactions.length > 0
            Repeater {
                model: root.reactions
                AbstractButton {
                    id: chip
                    required property var modelData
                    height: 28; width: label.implicitWidth + 18
                    Accessible.name: qsTr("%1, %2").arg(modelData.emoji).arg(modelData.names || modelData.count)
                    onClicked: Session.chat.toggleReaction(root.msgId, modelData.emoji)
                    hoverEnabled: true
                    contentItem: Txt { id: label; horizontalAlignment: Text.AlignHCenter; text: chip.modelData.emoji + " " + chip.modelData.count; font.pixelSize: 13; font.weight: Font.DemiBold; color: Theme.chatInk }
                    background: Rectangle { radius: 14; color: chip.modelData.mine ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, Theme.dark ? .28 : .3) : Theme.framed ? Theme.line : Qt.rgba(1, 1, 1, .12)
                                            border.width: chip.modelData.mine ? 1 : 0; border.color: Theme.accentInk }
                    Tip { shown: chip.hovered; text: chip.modelData.names }
                }
            }
        }
        Txt { visible: root.waiting; x: root.isSelf ? body.width - width : 0; text: qsTr("Goes out when the connection is back"); font.pixelSize: 13; color: Theme.chatInk2 }
        Txt { visible: root.isSelf && !root.waiting && Session.chat.seenBy > 0 && root.index === Session.chat.count - 1; x: body.width - width; font.pixelSize: 13; color: Theme.chatInk2
              text: Session.peopleCount > 2 ? qsTr("Seen by %1").arg(Session.chat.seenBy) : qsTr("Seen") }
    }

    Component {
        id: picture
        AbstractButton {
            id: frame
            readonly property size s: root.model.imageSize ?? Qt.size(0, 0)
            readonly property real k: s.width > 0 ? Math.min(1, body.width / s.width, 300 / s.height) : 1
            implicitWidth: s.width > 0 ? Math.max(90, s.width * k) : 200; implicitHeight: s.width > 0 ? Math.max(60, s.height * k) : 130
            // Not loaded by itself (a setting, or too large), or it did not arrive.
            readonly property string todo: ({ offered: qsTr("Show picture"), failed: qsTr("Did not arrive. Try again") })[root.model.fileState] ?? ""
            onClicked: root.model.fileState === "offered" ? Session.chat.acceptFile(root.msgId)
                       : root.model.fileState === "failed" ? Session.chat.retryFile(root.msgId) : Session.chat.openFile(root.msgId)
            Accessible.name: qsTr("Picture from %1").arg(root.sender) + (todo ? ", " + todo : "")
            contentItem: Item {
                Rectangle { anchors.fill: parent; radius: 14; color: Theme.line; visible: img.status !== AnimatedImage.Ready }
                Column {
                    anchors.centerIn: parent; width: parent.width - 16; spacing: 6; visible: !!frame.todo && img.status !== AnimatedImage.Ready
                    Icon { anchors.horizontalCenter: parent.horizontalCenter; name: root.model.fileState === "failed" ? "repeat" : "image"; size: 22; color: Theme.chatInk2 }
                    Txt { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap; font.pixelSize: 14; color: Theme.chatInk; text: frame.todo }
                }
                Spinner { anchors.centerIn: parent; visible: root.model.fileState === "moving"; size: 26; color: Theme.chatInk2 }
                AnimatedImage { id: img; anchors.fill: parent; source: root.model.fileUrl ?? ""; asynchronous: true; visible: false; layer.enabled: true; playing: root.visible && Application.active }
                Rectangle { id: m; anchors.fill: parent; radius: 14; visible: false; layer.enabled: true }
                MultiEffect { anchors.fill: parent; source: img; maskEnabled: true; maskSource: m; visible: img.status === AnimatedImage.Ready; maskThresholdMin: .5; maskSpreadAtMin: 1 }
            }
        }
    }
    Component { id: fileCard; FileCard { row: root.model; msgId: root.msgId; ink: root.isSelf ? Theme.selfInk : Theme.otherInk } }
}
