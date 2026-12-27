import QtQuick
import SyncPlay

Glass {
    id: root
    visible: Player.statsOn && Player.stats.length > 0
    readonly property real names: 158
    radius: 14; width: Math.min(460, (parent?.width ?? 460) - 48); height: col.height + 28; strength: .85; shadow: 0
    Column {
        id: col
        x: 18; y: 14; width: parent.width - 36; spacing: 3
        Repeater {
            model: Player.stats
            Row { required property var modelData
                Txt { width: root.names; text: modelData.name; font.pixelSize: 13; color: Theme.ink2 }
                Txt { width: col.width - root.names; text: modelData.value; font.pixelSize: 13; font.features: ({tnum: 1}); wrapMode: Text.Wrap; elide: Text.ElideNone } }
        }
    }
}
