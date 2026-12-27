import QtQuick
import SyncPlay
import QtQuick.Shapes

// Line icons drawn as curves: sharp at every size and recoloured for free.
Item {
    id: root
    property string name
    property real size: 20
    property color color: Theme.ink
    property real weight: 1.7
    implicitWidth: size; implicitHeight: size

    readonly property var paths: ({
        play: "M7 4.5v15l12-7.5z",
        pause: "M8 5v14M16 5v14",
        next: "M6 5v14l9-7zM18 5v14",
        previous: "M18 5v14l-9-7zM6 5v14",
        volume: "M4 9.5v5h3.5L12 18V6L7.5 9.5zM15.5 9a4 4 0 0 1 0 6M18 6.5a8 8 0 0 1 0 11",
        mute: "M4 9.5v5h3.5L12 18V6L7.5 9.5zM16 9.500l5 5M21 9.500l-5 5",
        captions: "M3.5 6h17v12h-17zM7 14h4M13.5 14H17M7 10.5h2.5M12 10.5h5",
        full: "M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5",
        window: "M9 4v5H4M15 4v5h5M9 20v-5H4M15 20v-5h5",
        chat: "M4 5h16v11H10l-4.5 4v-4H4z",
        send: "M4 12 20 4l-5 16-3.5-6.5z",
        stop: "M6.5 6.5h11v11h-11z",
        shape: "M3.5 6h17v12h-17zM7 12.500V9.500h3M17 11.500v3h-3",
        note: "M9 17.500V6l10-2v11.500M9 17.500a2.500 2.500 0 1 1-5 0 2.500 2.500 0 0 1 5 0M19 15.500a2.500 2.500 0 1 1-5 0 2.500 2.500 0 0 1 5 0",
        edit: "M4 20 L4.9 15.9 L16.2 4.6 A1.9 1.9 0 0 1 19.4 7.8 L8.1 19.1 Z M14 6.8 L17.2 10",
        smile: "M12 3a9 9 0 1 0 0 18 9 9 0 0 0 0-18M8.5 14.5a4.5 4.5 0 0 0 7 0M9 9.5v.01M15 9.5v.01",
        plus: "M12 5v14M5 12h14",
        reply: "M10 6 4 11.5l6 5.5v-3.5c5 0 8 1.500 10 4.5-.5-6-4-9.5-10-9.5z",
        mic: "M12 3a3 3 0 0 0-3 3v5a3 3 0 0 0 6 0V6a3 3 0 0 0-3-3M5.5 11.5a6.5 6.5 0 0 0 13 0M12 18v3",
        micOff: "M9 9v2a3 3 0 0 0 5 2.200M15 10V6a3 3 0 0 0-5.800-1M5.5 11.5a6.5 6.5 0 0 0 11 4.700M12 18v3M4 4l16 16",
        hangup: "M3 14.500c5-5.500 13-5.500 18 0l-2 2.500-4-1.500v-2.500a12 12 0 0 0-6 0v2.500L5 17z",
        link: "M10 14a4 4 0 0 0 6 .5l3-3a4 4 0 0 0-5.7-5.7L12 7M14 10a4 4 0 0 0-6-.5l-3 3a4 4 0 0 0 5.7 5.7L12 17",
        folder: "M3.5 6h6l2 2.5h9V19h-17z",
        people: "M9 11a3.5 3.5 0 1 0 0-7 3.5 3.5 0 0 0 0 7M2.5 20c.5-4 3-6 6.5-6s6 2 6.5 6M16 4.5a3.5 3.5 0 0 1 0 6.5M18 14.5c2 .8 3.200 2.700 3.500 5.500",
        close: "M6 6l12 12M18 6 6 18",
        minimise: "M6 12h12",
        maximise: "M6.5 6.5h11v11h-11z",
        restore: "M6.500 9.500h8v8h-8zM9.500 9.500v-3h8v8h-3",
        back: "M14.5 5 8 12l6.5 7",
        forward: "M9.5 5l6.500 7-6.500 7",
        down: "M5 9l7 7 7-7",
        up: "M5 15l7-7 7 7",
        check: "M5 12.5l4.5 4.5L19 7.5",
        settings: "M4 7h9M17 7h3M4 17h3M11 17h9M15 4.5v5M9 14.500v5",
        float: "M3.5 5h17v14h-17zM6.5 12h6M6.5 15.5h9",
        side: "M3.500 5h17v14h-17zM14.500 5v14",
        copy: "M8.5 8.5H20V20H8.5zM15.5 8.5V4H4v11.5h4.5",
        list: "M8 6h12M8 12h12M8 18h12M4 6v.01M4 12v.01M4 18v.01",
        camera: "M4 8h3.500l1.500-2.500h6L16.500 8H20v11H4zM12 16.500a3.300 3.300 0 1 0 0-6.600 3.300 3.300 0 0 0 0 6.600",
        speed: "M4.500 17.500a9 9 0 1 1 15 0M12 13l4-4.500",
        trash: "M5 7h14M9.500 7V4.500h5V7M7 7l1 13h8l1-13M10.500 10.500v6M13.500 10.500v6",
        download: "M12 4v11M7 10.500l5 5 5-5M5 20h14",
        file: "M6 3.500h8l4 4V20.500H6zM14 3.500v4h4",
        image: "M4 5h16v14H4zM4 16l4.500-4.500 4 4 2.500-2.500 5 4.500M15.500 9.500v.01",
        search: "M10.500 17a6.500 6.500 0 1 0 0-13 6.500 6.500 0 0 0 0 13M15.500 15.500 20 20",
        shuffle: "M4 7h3c5 0 5 10 10 10h3M4 17h3c5 0 5-10 10-10h3M17.500 4.500 20 7l-2.500 2.500M17.500 14.500 20 17l-2.500 2.500",
        jumpBack: "M4.500 4.500v4.700h4.700M5 9a8 8 0 1 1-.9 4.500",
        jumpForward: "M19.500 4.500v4.700h-4.700M19 9a8 8 0 1 0 .9 4.500",
        repeat: "M5 11V8.500h13M15.500 6 18 8.500 15.500 11M19 13v2.500H6M8.500 13 6 15.500 8.500 18",
        repeatOne: "M5 11V8.500h13M15.500 6 18 8.500 15.500 11M19 13v2.500H6M8.500 13 6 15.500 8.500 18M12 11v3",
        more: "M6 12v.01M12 12v.01M18 12v.01",
        lock: "M6 11h12v9H6zM8.500 11V8a3.500 3.500 0 0 1 7 0v3",
        globe: "M12 3.500a8.500 8.500 0 1 0 0 17 8.500 8.500 0 0 0 0-17M3.500 12h17M12 3.500c5 5 5 12 0 17M12 3.500c-5 5-5 12 0 17",
        home: "M4 11l8-7 8 7v9h-5.500v-5.500h-5V20H4z",
        wifi: "M3.500 9.500a12.500 12.500 0 0 1 17 0M6.500 13a8 8 0 0 1 11 0M9.500 16.300a3.800 3.800 0 0 1 5 0M12 19.500v.01",
        info: "M12 3.500a8.500 8.500 0 1 0 0 17 8.500 8.500 0 0 0 0-17M12 11v5M12 8v.01",
        warn: "M12 4 2.500 20h19zM12 10v4.500M12 17.300v.01",
        moment: "M4 6h16v12H4zM4 10h16M8 6l-2 4M13 6l-2 4M18 6l-2 4"
    })
    Shape {
        width: 24; height: 24
        anchors.centerIn: parent
        scale: root.size / 24
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: root.color
            strokeWidth: root.weight
            fillColor: ["play", "send", "next", "previous", "stop"].includes(root.name) ? root.color : "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: root.paths[root.name] ?? "" }
        }
    }
}
