import QtQuick
import QtQuick.Shapes

// The curve and the head of an arrow, as Marks.arrow() works them out.
ShapePath {
    required property var line

    fillColor: "transparent"
    capStyle: ShapePath.RoundCap
    joinStyle: ShapePath.RoundJoin
    startX: line.from.x
    startY: line.from.y

    PathQuad { controlX: line.bend.x; controlY: line.bend.y; x: line.to.x; y: line.to.y }
    PathMove { x: line.one.x; y: line.one.y }
    PathLine { x: line.to.x; y: line.to.y }
    PathLine { x: line.other.x; y: line.other.y }
}
