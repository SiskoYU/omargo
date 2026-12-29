import QtQuick
import QtQuick.Shapes

// A small line drawing on a 16 by 16 grid, in any colour and size.
Item {
    id: icon

    property string name
    property color color: Look.text
    property real size: 16
    property real weight: 1.5
    property bool hollow: false

    readonly property var drawings: ({
        // Omargo itself: the pointer it moves.
        "pointer": "M2.6 1.8 L14 7.3 L8.9 8.9 L6.6 13.9 Z",
        "microphone": "M8 1.75 a2.25 2.25 0 0 1 2.25 2.25 v3.5 a2.25 2.25 0 0 1 -4.5 0 v-3.5 a2.25 2.25 0 0 1 2.25 -2.25 Z M3.5 7.5 a4.5 4.5 0 0 0 9 0 M8 12 v2.25",
        "gear": "M6.84 3.14 L7.01 1.47 L8.99 1.47 L9.16 3.14 L10.62 3.74 L11.92 2.68 L13.32 4.08 L12.26 5.38 L12.86 6.84 L14.53 7.01 L14.53 8.99 L12.86 9.16 L12.26 10.62 L13.32 11.92 L11.92 13.32 L10.62 12.26 L9.16 12.86 L8.99 14.53 L7.01 14.53 L6.84 12.86 L5.38 12.26 L4.08 13.32 L2.68 11.92 L3.74 10.62 L3.14 9.16 L1.47 8.99 L1.47 7.01 L3.14 6.84 L3.74 5.38 L2.68 4.08 L4.08 2.68 L5.38 3.74 Z M8 5.8 a2.2 2.2 0 1 0 .01 0 Z",
        "plus": "M8 3 v10 M3 8 h10",
        "check": "M3 8.5 L6.5 12 L13 4.5",
        "close": "M4 4 L12 12 M12 4 L4 12",
        "down": "M4 6 L8 10 L12 6",
        "copy": "M5.75 5.75 h7.5 v7.5 h-7.5 Z M3.5 10.25 h-.75 v-7.5 h7.5 v.75",
        "warning": "M8 2.25 L14.5 13.5 H1.5 Z M8 6.5 v3.25 M8 11.6 v.1",
        "pause": "M5.5 3.5 v9 M10.5 3.5 v9",
        "stop": "M4.25 4.25 h7.5 v7.5 h-7.5 Z",
        "here": "M2 3 h12 v8 h-12 Z M5.5 13.75 h5 M8 11 v2.75",
        "away": "M9.5 2.5 h4 v4 M13.5 2.5 L7.5 8.5 M6.5 3.5 h-4 v10 h10 v-4",
        "shield": "M8 1.75 L13.5 4 v4 c0 3.2 -2.3 5.3 -5.5 6.25 c-3.2 -.95 -5.5 -3.05 -5.5 -6.25 v-4 Z",
        "clock": "M8 2 a6 6 0 1 0 .01 0 Z M8 4.75 v3.5 l2.25 1.5",
        "question": "M5.4 5.6 a2.6 2.6 0 1 1 3.9 2.25 c-.85 .5 -1.3 1 -1.3 2 M8 12.6 v.1",
        "chip": "M4.25 4.25 h7.5 v7.5 h-7.5 Z M6.5 1.75 v2.5 M9.5 1.75 v2.5 M6.5 11.75 v2.5 M9.5 11.75 v2.5 M1.75 6.5 h2.5 M1.75 9.5 h2.5 M11.75 6.5 h2.5 M11.75 9.5 h2.5",
        "monitor": "M2 2.75 h12 v8 h-12 Z M5.5 13.5 h5 M8 10.75 v2.75",
        "sidebar": "M1.75 2.75 h12.5 v10.5 h-12.5 Z M10 2.75 v10.5",
        "window": "M1.75 2.75 h12.5 v10.5 h-12.5 Z M1.75 5.9 h12.5 M4 4.35 h.01 M6 4.35 h.01",
        "keyboard": "M1.5 3.75 h13 v8.5 h-13 Z M4 6.6 h.01 M6.65 6.6 h.01 M9.35 6.6 h.01 M12 6.6 h.01 M5 9.6 h6",
        "speaker": "M1.75 6 h2.5 L7.75 3 v10 L4.25 10 h-2.5 Z M10.25 5.75 a3.2 3.2 0 0 1 0 4.5 M12.25 3.75 a6 6 0 0 1 0 8.5",
        "person": "M8 2 a2.75 2.75 0 1 0 .01 0 Z M2.75 14 v-.75 a3.5 3.5 0 0 1 3.5 -3.5 h3.5 a3.5 3.5 0 0 1 3.5 3.5 v.75",
        "sliders": "M1.75 5 h2.75 M8 5 h6.25 M6.25 3.25 a1.75 1.75 0 1 0 .01 0 Z M1.75 11 h6.25 M11.5 11 h2.75 M9.75 9.25 a1.75 1.75 0 1 0 .01 0 Z",
        "play": "M4.5 2.75 L12.75 8 L4.5 13.25 Z",
        "history": "M2.25 5.6 A6.25 6.25 0 1 1 1.95 9.6 M2 2.4 v3.35 h3.35 M8 4.75 v3.5 l2.25 1.5",
        "key": "M10.5 1.75 a3.75 3.75 0 1 1 -.01 0 Z M7.85 8.15 L2 14 M3.75 12.25 l1.75 1.75 M6 10 l1.5 1.5",
        "pen": "M10.75 2.5 l2.75 2.75 L5.25 13.5 l-3.25 .5 l.5 -3.25 Z M9 4.25 l2.75 2.75",
        "muted": "M5.75 6 v1.5 a2.25 2.25 0 0 0 3.3 1.99 M10.25 6.9 v-2.9 a2.25 2.25 0 0 0 -4.1 -1.27 M3.5 7.5 a4.5 4.5 0 0 0 7.1 3.67 M12.5 7.5 a4.5 4.5 0 0 1 -.35 1.75 M8 12 v2.25 M2.5 2 L13.5 14",
        "send": "M8 13.5 V2.75 M3.5 7.25 L8 2.75 L12.5 7.25",
        "up": "M4 10 L8 6 L12 10",
        "back": "M10 4 L6 8 L10 12",
        "next": "M6 4 L10 8 L6 12",
        "search": "M7 2.25 a4.75 4.75 0 1 0 .01 0 Z M10.5 10.5 L14 14",
        "trash": "M2.5 4.25 h11 M6 4.25 v-2 h4 v2 M3.75 4.25 l.6 9.5 h7.3 l.6 -9.5 M6.6 7 v4 M9.4 7 v4",
        "refresh": "M13.5 8 a5.5 5.5 0 1 1 -1.6 -3.9 L13.75 6 M13.75 2.5 V6 H10.25",
        "safe": "M8 1.75 L13.5 4 v4 c0 3.2 -2.3 5.3 -5.5 6.25 c-3.2 -.95 -5.5 -3.05 -5.5 -6.25 v-4 Z M5.5 8 L7.25 9.75 L10.5 6.25",
        "keycap": "M2.25 2.5 h11.5 v11 h-11.5 Z M5.25 8.75 v1.75 h5.5 v-1.75",
        "globe": "M8 1.75 a6.25 6.25 0 1 0 .01 0 Z M1.75 8 h12.5 M8 1.75 c-3.6 3.4 -3.6 9.1 0 12.5 c3.6 -3.4 3.6 -9.1 0 -12.5",
        "cookie": "M8 1.75 a6.25 6.25 0 1 0 6.25 6.25 a2.6 2.6 0 0 1 -3.1 -3.1 a2.6 2.6 0 0 1 -3.15 -3.15 Z M5.4 6.6 h.01 M6 10.6 h.01 M9.75 9.75 h.01",
        "tag": "M2 2.25 h5.75 L14 8.5 L8.25 14.25 L2 8 Z M5 5.25 h.01",
        "bug": "M8 4.5 a3.25 3.25 0 0 1 3.25 3.25 v2.5 a3.25 3.25 0 0 1 -6.5 0 v-2.5 a3.25 3.25 0 0 1 3.25 -3.25 Z M5.75 2 L7 4.4 M10.25 2 L9 4.4 M4.75 9 H1.75 M11.25 9 h3 M5 6.4 L2.5 4.75 M11 6.4 L13.5 4.75 M5 11.6 L2.5 13.5 M11 11.6 L13.5 13.5",
        "dots": "M4 8 h.01 M8 8 h.01 M12 8 h.01"
    })
    readonly property bool solid: !hollow && ["pointer", "stop", "play"].includes(name)

    implicitWidth: size
    implicitHeight: size

    // A Shape takes the size of its lines, so the grid is the item around it.
    Shape {
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            scale: Qt.size(icon.size / 16, icon.size / 16)
            strokeColor: icon.color
            strokeWidth: icon.weight * icon.size / 16
            fillColor: icon.solid ? icon.color : "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: icon.drawings[icon.name] || "" }
        }
    }
}
