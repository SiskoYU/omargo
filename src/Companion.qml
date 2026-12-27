import QtQuick
import QtQuick.Shapes

// Omargo's own pointer. The colour is the accent, and the edge around it is
// whichever of black and white the accent stands out from, so that it is seen
// on any window.
Item {
    id: companion

    property bool pressed: false

    width: 26
    height: 26
    transformOrigin: Item.TopLeft
    scale: pressed ? 0.8 : 1
    Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeColor: Qt.alpha(theme.accentForeground, 0.55)
            strokeWidth: 5
            fillColor: "transparent"
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: "M3 3 L23 11.5 L13.6 14.6 L9.8 23.5 Z" }
        }
        ShapePath {
            strokeColor: theme.accent
            strokeWidth: 2
            fillColor: theme.accent
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: "M3 3 L23 11.5 L13.6 14.6 L9.8 23.5 Z" }
        }
    }
}
