pragma Singleton
import QtQuick
import SyncPlay

// Colours, type and shape of the six looks. One layout, driven by these tokens:
//   framed  the film sits in a frame with panels around it; otherwise it fills the window
//           and the panels float over it as glass
//   blur    panels show the blurred film behind them
QtObject {
    id: root

    readonly property var themes: [
        {id: "glass", name: qsTr("Dark glass"), colors: ["#071017", "#163a48", "#6fe0ea"]},
        {id: "daylight", name: qsTr("Daylight"), colors: ["#ffffff", "#e9e9e4", "#1f4bff"]},
        {id: "blackout", name: qsTr("Blackout"), colors: ["#000000", "#1c1c1c", "#ffffff"]},
        {id: "theatre", name: qsTr("Theatre"), colors: ["#2b0a12", "#8f1f33", "#ffb27d"]},
        {id: "pop", name: qsTr("Pop"), colors: ["#ffd23f", "#ff8fb1", "#4cc9f0"]},
        {id: "hifi", name: qsTr("Hi-fi"), colors: ["#d2cec6", "#c9d3b4", "#f2541b"]}
    ]

    readonly property var _defs: ({
        glass: {
            art: ["#07131b", "#1b6a85", "#a8f0ff"],
            dark: true, framed: false, blur: true,
            bg: "#071017", bg2: "#071017", ink: "#f2f8fa", ink2: "#c3d0d6", ink3: "#90a3ac",
            accent: "#6fe0ea",
            panel: "#0a131a", bar: "#0a131a", chat: "#0a131a", chatInk: "#f2f8fa", chatInk2: "#b9c8cf",
            fill: Qt.rgba(1, 1, 1, .12), fillHover: Qt.rgba(1, 1, 1, .19), hover: Qt.rgba(1, 1, 1, .1),
            field: Qt.rgba(1, 1, 1, .1), line: Qt.rgba(1, 1, 1, .1), track: Qt.rgba(1, 1, 1, .24),
            border: Qt.rgba(1, 1, 1, .13), borderWidth: 1, shadow: .42, shine: .11,
            other: "transparent", otherInk: "#f2f8fa",
            radius: 22, radiusM: 14, radiusS: 10, play: "#ffffff", onPlay: "#071017",
            family: "Figtree", display: "Figtree", mono: "Figtree", displayWeight: 700,
            fonts: ["Figtree-Regular", "Figtree-Medium", "Figtree-SemiBold", "Figtree-Bold", "Figtree-ExtraBold"]
        },
        daylight: {
            art: ["#0a0f2a", "#2a4cc8", "#c8d6ff"],
            dark: false, framed: true, blur: false,
            bg: "#ffffff", bg2: "#ffffff", ink: "#15171c", ink2: "#585d66", ink3: "#747983",
            accent: "#1f4bff",
            panel: "#ffffff", bar: "#ffffff", chat: "#f3f3f0", chatInk: "#15171c", chatInk2: "#5c616a",
            fill: "#ecece8", fillHover: "#e0e0db", hover: Qt.rgba(0, 0, 0, .06),
            field: "#ffffff", line: Qt.rgba(0, 0, 0, .1), track: Qt.rgba(0, 0, 0, .15),
            border: Qt.rgba(0, 0, 0, .08), borderWidth: 1, shadow: .14, shine: 0,
            other: "#ffffff", otherInk: "#15171c",
            radius: 22, radiusM: 13, radiusS: 9, play: "", onPlay: "", barFlat: true,
            family: "Instrument Sans", display: "Instrument Sans", mono: "Instrument Sans", displayWeight: 700,
            fonts: ["InstrumentSans-Regular", "InstrumentSans-SemiBold", "InstrumentSans-Bold"]
        },
        blackout: {
            art: ["#0a0a0a", "#4e4e54", "#ffffff"],
            dark: true, framed: true, blur: false,
            bg: "#000000", bg2: "#000000", ink: "#ffffff", ink2: "#b0b0b0", ink3: "#8a8a8a",
            accent: "#ffffff",
            panel: "#0b0b0b", bar: "#000000", chat: "#000000", chatInk: "#ffffff", chatInk2: "#a8a8a8",
            fill: "#1d1d1d", fillHover: "#2b2b2b", hover: "#1c1c1c",
            field: "#141414", line: "#262626", track: "#3a3a3a",
            border: "#2a2a2a", borderWidth: 1, shadow: 0, shine: 0,
            other: "transparent", otherInk: "#ffffff",
            radius: 6, radiusM: 4, radiusS: 3, play: "#ffffff", onPlay: "#000000", barFlat: true, edge: true,
            family: "Schibsted Grotesk", display: "Schibsted Grotesk", mono: "Chivo Mono", displayWeight: 700,
            fonts: ["SchibstedGrotesk-Regular", "SchibstedGrotesk-SemiBold", "SchibstedGrotesk-Bold", "ChivoMono-Regular", "ChivoMono-Bold"]
        },
        theatre: {
            art: ["#20050b", "#a3182f", "#ffc09a"],
            dark: true, framed: true, blur: false,
            bg: "#4a0d1a", bg2: "#1d060c", ink: "#fff3e6", ink2: "#e3bfb2", ink3: "#c39a90",
            accent: "#ffb27d",
            panel: "#3a0c17", bar: "#3a0c17", chat: "#3a0c17", chatInk: "#fff3e6", chatInk2: "#dcb5a9",
            fill: "#6b1a2a", fillHover: "#7d2234", hover: Qt.rgba(1, .85, .75, .12),
            field: "#250710", line: Qt.rgba(1, .85, .75, .14), track: Qt.rgba(1, .85, .75, .26),
            border: Qt.rgba(1, .8, .65, .14), borderWidth: 1, shadow: .5, shine: .06,
            other: "#fff3e6", otherInk: "#33101a",
            radius: 18, radiusM: 12, radiusS: 9, play: "", onPlay: "", frame: "#12040a", frameWidth: 8,
            family: "DM Sans", display: "DM Serif Display", mono: "DM Sans", displayWeight: 400,
            fonts: ["DMSans-Regular", "DMSans-SemiBold", "DMSans-Bold", "DMSerifDisplay-Regular"]
        },
        pop: {
            art: ["#1a0f3d", "#d0437f", "#ffd0a0"],
            dark: false, framed: true, blur: false,
            bg: "#ffd23f", bg2: "#ffd23f", ink: "#17123a", ink2: "#4a3f52", ink3: "#5d5068",
            accent: "#ff5d8f",
            panel: "#fff6dc", bar: "#4cc9f0", chat: "#ff8fb1", chatInk: "#17123a", chatInk2: "#43224a",
            fill: "#ffffff", fillHover: "#fff0c2", hover: Qt.rgba(.09, .07, .23, .12),
            field: "#ffffff", line: Qt.rgba(.09, .07, .23, .2), track: Qt.rgba(1, 1, 1, .85),
            border: "#17123a", borderWidth: 4, shadow: 0, shine: 0,
            other: "#ffffff", otherInk: "#17123a", self: "#17123a", selfInk: "#ffffff", trackOn: "#17123a",
            radius: 26, radiusM: 14, radiusS: 10, play: "", onPlay: "", frame: "#17123a", frameWidth: 5,
            family: "Rubik", display: "Rubik", mono: "Rubik", displayWeight: 900,
            fonts: ["Rubik-Regular", "Rubik-SemiBold", "Rubik-Black"]
        },
        hifi: {
            art: ["#14110f", "#b8481c", "#ffd9b0"],
            dark: false, framed: true, blur: false,
            bg: "#dedbd4", bg2: "#bdb9b0", ink: "#22211f", ink2: "#4a4843", ink3: "#5e5b54",
            accent: "#f2541b",
            panel: "#dcd9d1", bar: "#d3cfc7", chat: "#c9d3b4", chatInk: "#1b2314", chatInk2: "#475039",
            fill: "#eceae5", fillHover: "#f8f7f4", hover: Qt.rgba(0, 0, 0, .08),
            field: "#f1efeb", line: Qt.rgba(0, 0, 0, .16), track: "#96928a",
            border: Qt.rgba(0, 0, 0, .22), borderWidth: 1, shadow: .28, shine: .55,
            other: "transparent", otherInk: "#1b2314", self: "#1b2314", selfInk: "#dfe8cc",
            radius: 12, radiusM: 7, radiusS: 5, play: "", onPlay: "", frame: "#191816", frameWidth: 12,
            family: "Chivo", display: "Chivo", mono: "Chivo Mono", displayWeight: 900,
            fonts: ["Chivo-Regular", "Chivo-SemiBold", "Chivo-Black", "ChivoMono-Regular", "ChivoMono-Bold"]
        }
    })
    readonly property var t: _defs[Settings.theme] ?? _defs.glass

    readonly property bool dark: t.dark
    readonly property bool framed: t.framed
    readonly property bool blur: t.blur
    readonly property bool barFlat: t.barFlat ?? false   // control bar without its own box
    readonly property bool edge: t.edge ?? false         // film touches the window edge
    readonly property var art: t.art                     // Home's picture: shadow, cloth, shine
    readonly property color bg: t.bg
    readonly property color bg2: t.bg2
    readonly property color ink: t.ink
    readonly property color ink2: t.ink2
    readonly property color ink3: t.ink3
    readonly property color panel: t.panel
    readonly property color bar: t.bar
    readonly property color chat: t.chat
    readonly property color chatInk: t.chatInk
    readonly property color chatInk2: t.chatInk2
    readonly property color fill: t.fill
    readonly property color fillHover: t.fillHover
    readonly property color hover: t.hover
    readonly property color field: t.field
    readonly property color line: t.line
    readonly property color track: t.track
    readonly property color border: t.border
    readonly property real borderWidth: t.borderWidth
    readonly property real shadow: t.shadow
    readonly property real shine: t.shine
    readonly property color other: t.other
    readonly property color otherInk: t.otherInk
    readonly property color frame: t.frame ?? "transparent"
    readonly property real frameWidth: t.frameWidth ?? 0
    readonly property real radius: t.radius
    readonly property real radiusM: t.radiusM
    readonly property real radiusS: t.radiusS
    readonly property real panelAlpha: t.blur ? Settings.glassStrength : 1

    // The theme's accent, the user's own, or the film's.
    property color accent: Settings.accentFromVideo && Player.hasMedia && Player.pictureColor.a > 0
                           ? Player.pictureColor : Settings.accent.valid ? Settings.accent : t.accent
    Behavior on accent { ColorAnimation { duration: root.ms(500) } }
    readonly property color accentText: luminance(accent) > .36 ? "#06181f" : "#ffffff"
    // The accent when it is used for words on a panel: pushed until it can be read.
    readonly property color accentInk: readable(accent, dark)
    readonly property color self: t.self ?? accent
    readonly property color selfInk: t.selfInk ?? accentText
    readonly property color trackOn: t.trackOn ?? accent
    // Behind the white knob of a switch the accent has to be darker.
    readonly property color switchOn: luminance(trackOn) > .34 && luminance(trackOn) < .9 ? Qt.darker(trackOn, 1.5) : trackOn
    readonly property color play: t.play ? t.play : accent
    readonly property color playInk: t.onPlay ? t.onPlay : accentText
    readonly property color danger: dark ? "#ff8a80" : "#b3261e"
    readonly property color good: dark ? "#a6e3a1" : "#1b6e35"
    readonly property color warn: dark ? "#ffd479" : "#8a5300"

    readonly property string family: { Fonts.load(t.fonts); return t.family }
    readonly property string display: { Fonts.load(t.fonts); return t.display }
    readonly property string mono: { Fonts.load(t.fonts); return t.mono }
    readonly property int displayWeight: t.displayWeight

    // Animation lengths go through here so "reduce motion" works everywhere.
    function ms(n) { return Settings.reduceMotion ? 0 : n }

    function luminance(c) {
        const f = v => v <= .03928 ? v / 12.92 : Math.pow((v + .055) / 1.055, 2.4)
        return .2126 * f(c.r) + .7152 * f(c.g) + .0722 * f(c.b)
    }
    function readable(c, onDark) {
        let k = c
        for (let i = 0; i < 8; ++i) {
            const l = luminance(k)
            if (onDark ? l > .3 : l < .16) break
            k = onDark ? Qt.lighter(k, 1.18) : Qt.darker(k, 1.18)
        }
        return k
    }

}
