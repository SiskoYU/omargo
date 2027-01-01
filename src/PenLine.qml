import QtQuick
import QtQuick.Shapes
import "Marks.js" as Marks

// A line as somebody would draw it with a pen, over whatever is there. It is drawn
// before their eyes, each after the one before it.
Item {
    id: item

    // {line, thick, closed, filled, straight, arrow, begins, takes}
    required property var pen
    required property color ink
    required property color casing
    property bool fresh: true
    property bool shown: false

    readonly property string path: pen.line.length > 1 ? Marks.path(pen.line, pen.straight, pen.closed) : ""
    // How much of it is there.
    property real drawn: fresh && pen.takes > 0 ? 0 : 1

    objectName: "pen"

    SequentialAnimation {
        running: item.shown && item.fresh && item.pen.takes > 0
        alwaysRunToEnd: true
        PauseAnimation { duration: item.pen.begins }
        NumberAnimation { target: item; property: "drawn"; from: 0; to: 1; duration: item.pen.takes; easing.type: Easing.InOutSine }
    }

    Shape {
        preferredRendererType: Shape.CurveRenderer
        visible: item.drawn > 0

        ShapePath {
            strokeColor: "transparent"
            strokeWidth: -1
            fillColor: item.pen.filled ? Qt.alpha(item.ink, 0.3 * item.drawn) : "transparent"
            PathSvg { path: item.path }
        }
        ShapePath {
            strokeColor: item.casing
            strokeWidth: item.pen.thick + 2.5
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            trim.end: item.drawn
            PathSvg { path: item.path }
        }
        ShapePath {
            strokeColor: item.ink
            strokeWidth: item.pen.thick
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            trim.end: item.drawn
            PathSvg { path: item.path }
        }
    }
    Shape {
        preferredRendererType: Shape.CurveRenderer
        visible: item.pen.arrow && item.drawn === 1 && item.path !== ""

        ShapePath {
            strokeColor: item.casing
            strokeWidth: item.pen.thick + 2.5
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: item.pen.arrow && item.path !== "" ? Marks.head(item.pen.line, item.pen.thick) : "" }
        }
        ShapePath {
            strokeColor: item.ink
            strokeWidth: item.pen.thick
            fillColor: "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: item.pen.arrow && item.path !== "" ? Marks.head(item.pen.line, item.pen.thick) : "" }
        }
    }
}
