import QtQuick
import SyncPlay

// A button that sits directly on a picture.
Btn {
    id: root
    ink: Theme.blur ? "#f2f8fa" : Theme.ink
    background: Glass {
        radius: Theme.radiusM; shadow: 0
        tint: Theme.blur ? "#ffffff" : root.hovered ? Theme.fillHover : Theme.fill
        strength: root.hovered ? .26 : .16
        Focus { shown: root.visualFocus; radius: Theme.radiusM + 3 }
    }
}
