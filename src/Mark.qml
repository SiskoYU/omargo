import QtQuick
import QtQuick.Shapes

// Omargo's own mark, the one of omargo.svg, in one colour of the theme.
Item {
    id: mark

    property color color: Look.accentText
    property real size: 28

    implicitWidth: size
    implicitHeight: size

    Shape {
        preferredRendererType: Shape.CurveRenderer
        // The drawing without the empty space around it.
        x: -9 * mark.size / 48
        y: -9 * mark.size / 48

        ShapePath {
            scale: Qt.size(mark.size / 48, mark.size / 48)
            strokeColor: mark.color
            strokeWidth: 5 * mark.size / 48
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            PathSvg { path: "M48.9 31.2 A18 18 0 1 0 28.4 49.6" }
        }
        ShapePath {
            scale: Qt.size(mark.size / 48, mark.size / 48)
            strokeColor: mark.color
            strokeWidth: 3 * mark.size / 48
            fillColor: mark.color
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: "M29.5 28.2 L54 37.6 L43.4 42.4 L38.6 53 Z" }
        }
    }
}
