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
        "chip": "M4.25 4.25 h7.5 v7.5 h-7.5 Z M6.5 1.75 v2.5 M9.5 1.75 v2.5 M6.5 11.75 v2.5 M9.5 11.75 v2.5 M1.75 6.5 h2.5 M1.75 9.5 h2.5 M11.75 6.5 h2.5 M11.75 9.5 h2.5"
    })
    readonly property bool solid: !hollow && (name === "pointer" || name === "stop")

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
