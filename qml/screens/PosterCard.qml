import QtQuick
import QtQuick.Window
import SyncPlay
import QtQuick.Controls.Basic
import QtQuick.Effects

AbstractButton {
    id: root
    required property int index
    required property string path
    required property string title
    required property string leftText
    required property real progress
    required property string poster
    required property bool isStream
    required property bool missing
    property color ink: Theme.ink
    property color ink2: Theme.ink2
    focusPolicy: Qt.TabFocus
    hoverEnabled: true
    Accessible.name: title + ", " + leftText
    onClicked: if (!missing) Control.open(path); else App.toast(qsTr("This file was moved or deleted."), "warn")
    opacity: missing ? .5 : 1
    contentItem: Item {
        Item {
            id: pic
            width: parent.width; height: parent.width * .44
            scale: root.hovered ? 1.025 : 1
            Behavior on scale { NumberAnimation { duration: Theme.ms(180); easing.type: Easing.OutCubic } }
            RectangularShadow { anchors.fill: parent; radius: Theme.radiusM; blur: 26; offset.y: 10; color: "#66000000" }
            Item {
                anchors.fill: parent
                layer.enabled: true; layer.smooth: true
                layer.effect: MultiEffect { maskEnabled: true; maskSource: mask; maskThresholdMin: .5; maskSpreadAtMin: 1 }
                Rectangle { anchors.fill: parent; gradient: Gradient { GradientStop { position: 0; color: "#1d4353" } GradientStop { position: 1; color: "#0c1f29" } } }
                Icon { anchors.centerIn: parent; name: root.isStream ? "globe" : "play"; size: 34; color: "#7fa5b2"; visible: image.status !== Image.Ready }
                Image {
                    id: image
                    anchors.fill: parent
                    source: root.poster; asynchronous: true
                    fillMode: Image.PreserveAspectCrop
                    sourceSize.width: 640
                }
                Rectangle { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } height: 46
                    gradient: Gradient { GradientStop { position: 0; color: "transparent" } GradientStop { position: 1; color: "#80000000" } } }
                Rectangle {
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 12; bottomMargin: 10 }
                    height: 4; radius: 2; color: "#59ffffff"
                    Rectangle { height: 4; radius: 2; width: parent.width * root.progress; color: "#ffffff" }
                }
            }
            Rectangle { id: mask; anchors.fill: parent; radius: Theme.radiusM; visible: false; layer.enabled: true }
            Focus { shown: root.visualFocus; radius: Theme.radiusM + 3 }
        }
        IconBtn {
            anchors { right: pic.right; top: pic.top; margins: 6 }
            visible: root.hovered || hovered
            size: 32; iconSize: 14; name: "close"; label: qsTr("Remove from the list"); ink: "#ffffff"; fill: "#99000000"; fillHover: "#cc000000"
            onClicked: { Library.remove(root.index); (root.Window.window as Main).toasts.offer(qsTr("Removed from the list"), qsTr("Undo"), () => Library.undoRemove()) }
        }
        Txt { id: name; anchors { top: pic.bottom; topMargin: 9 } width: parent.width; text: root.title; color: root.ink; font.weight: Font.DemiBold }
        Txt { anchors.top: name.bottom; width: parent.width; text: root.missing ? qsTr("File not found") : root.leftText; color: root.ink2; font.pixelSize: 14 }
    }
}
