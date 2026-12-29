import QtQuick
import QtQuick.Shapes

// Omargo's own pointer, in the place of the ordinary one while it is at work. It
// is at its x and y with the very end of its tip, whatever its size. The colour is
// the accent, and the edge around it is whichever of black and white the accent
// stands out from, so that it is seen on any window.
Item {
    id: companion

    // As big as an ordinary pointer until then.
    property bool grown: false
    property bool pressed: false

    width: 36
    height: 37
    transformOrigin: Item.TopLeft
    scale: !grown ? 0.5 : pressed ? 0.8 : 1
    Behavior on scale { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }

    Shape {
        anchors.fill: parent
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeColor: Qt.alpha(theme.accentForeground, 0.55)
            strokeWidth: 8
            fillColor: "transparent"
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: "M1 1 L33 14.6 L18 19.6 L11.9 33.8 Z" }
        }
        ShapePath {
            strokeColor: theme.accent
            strokeWidth: 3
            fillColor: theme.accent
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: "M1 1 L33 14.6 L18 19.6 L11.9 33.8 Z" }
        }
    }
}
