import QtQuick
import QtQuick.Shapes

// Omargo's own mark, live-themed: a concentric orbital O with a three-bar voice pulse.
Item {
    id: mark

    property color color: Look.text
    property color accent: Look.accentText
    property real size: 28

    implicitWidth: size
    implicitHeight: size

    Shape {
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            scale: Qt.size(mark.size / 32, mark.size / 32)
            strokeColor: mark.color
            strokeWidth: 2.2 * mark.size / 32
            fillColor: "transparent"
            capStyle: ShapePath.FlatCap
            joinStyle: ShapePath.MiterJoin
            PathSvg { path: "M16 24.2 L16 29 A13 13 0 1 1 25.35 25.03 M24.02 14.30 A8.2 8.2 0 1 1 19.85 8.76 M3 16 H7.8" }
        }
        ShapePath {
            scale: Qt.size(mark.size / 32, mark.size / 32)
            strokeColor: mark.accent
            strokeWidth: 1.8 * mark.size / 32
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            PathSvg { path: "M12.8 14.6 V17.4 M16 12.4 V19.6 M19.2 14.6 V17.4" }
        }
    }
}
