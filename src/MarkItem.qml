import QtQuick
import QtQuick.Shapes
import Omargo.Scene
import "Marks.js" as Marks

// One mark on the desktop: a ring or a box around something, an arrow at it, a color over
// it, or only a note, with its words on a plate of their own. Or what is drawn there: a
// line as with a pen, or something in 3D.
Item {
    id: marked

    // {shape, color, x, y, width, height, label, number, there}, on this monitor.
    required property var mark
    // {side, x, y, width, height} of the label, once it has a place.
    property var place: null
    property bool fresh: true
    // It comes up once, and not again each time that everything gets its place. What was there
    // already, and only sets off, doesn't.
    property bool cameUp: !!mark.there
    // On its way it can be as in a mirror, and between that and 1 it turns round. What is
    // written there stays readable.
    property real flip: 1
    property bool moves: false
    property bool sideways: false
    property bool passing: false

    readonly property var around: Marks.outline(mark)
    // Also while it is on another monitor.
    readonly property size plateSize: plate.shown ? Qt.size(plate.width, plate.height) : Qt.size(0, 0)
    readonly property color ink: Look.inks[mark.color] || theme.accent
    // Black or white, whichever that stands out from: with it, a line is seen on
    // every background.
    readonly property color contrasting: Look.inks[mark.color] ? Look.over(ink) : theme.accentForeground
    readonly property color casing: Qt.alpha(contrasting, 0.5)
    readonly property bool ring: mark.shape === "circle" || mark.shape === "box"

    anchors.fill: parent
    opacity: place ? 1 : 0

    NumberAnimation {
        running: marked.fresh && !marked.cameUp && marked.place !== null
        onFinished: marked.cameUp = true
        target: marked
        property: "opacity"
        from: 0
        to: 1
        duration: 160
        // Arranged anew halfway, it is no longer fresh, and still has to get there.
        alwaysRunToEnd: true
    }

    Rectangle {
        objectName: "highlight"
        visible: marked.mark.shape === "highlight"
        x: marked.around.x
        y: marked.around.y
        width: marked.around.width
        height: marked.around.height
        radius: Math.min(4, theme.radius)
        color: Qt.alpha(marked.ink, 0.28)
        border.width: 1
        border.color: Qt.alpha(marked.ink, 0.7)
    }

    Loader {
        active: !!marked.mark.pen
        transform: Scale { xScale: marked.flip }
        sourceComponent: PenLine {
            pen: marked.mark.pen
            ink: marked.ink
            casing: marked.casing
            fresh: marked.fresh
            shown: marked.place !== null
        }
    }
    Loader {
        active: !!marked.mark.model
        x: marked.mark.x
        y: marked.mark.y
        transform: Scale { origin.x: -marked.mark.x; xScale: marked.flip }
        sourceComponent: SceneItem {
            objectName: "scene"
            goesOn: !!marked.mark.there
            bare: marked.moves
            passing: marked.passing
            // So that its front points right where it goes.
            rotation: marked.sideways ? -lean : 0
            width: marked.mark.width
            height: marked.mark.height
            model: marked.mark.model
            surface: Look.surface
            ink: Look.text
            edge: Look.line
            radius: Math.max(theme.radius, 0)
            font.pixelSize: Look.body
        }
    }

    Rectangle {
        id: outer
        objectName: "ring"
        visible: marked.ring
        x: marked.around.x - 1.5
        y: marked.around.y - 1.5
        width: marked.around.width + 3
        height: marked.around.height + 3
        color: "transparent"
        radius: marked.mark.shape === "circle" ? height / 2 : theme.radius > 0 ? theme.radius + 1.5 : 0
        border.width: 6
        border.color: marked.casing

        Rectangle {
            anchors.fill: parent
            anchors.margins: 1.5
            color: "transparent"
            radius: Math.max(0, outer.radius - 1.5)
            border.width: 3
            border.color: marked.ink
        }

        // It closes in on what it marks, once.
        NumberAnimation on scale {
            running: marked.fresh && !marked.cameUp && marked.ring && marked.place !== null
            from: 1 + 24 / Math.max(80, outer.width)
            to: 1
            duration: 180
            easing.type: Easing.OutCubic
            alwaysRunToEnd: true
        }
    }

    Shape {
        id: arrow
        objectName: "arrow"
        readonly property var line: visible ? Marks.arrow(marked.place, marked.around) : { from: Qt.point(0, 0), to: Qt.point(0, 0), bend: Qt.point(0, 0), one: Qt.point(0, 0), other: Qt.point(0, 0) }

        visible: marked.mark.shape === "arrow" && marked.place !== null
        preferredRendererType: Shape.CurveRenderer

        ArrowLine { strokeColor: marked.casing; strokeWidth: 7; line: arrow.line }
        ArrowLine { strokeColor: marked.ink; strokeWidth: 3.5; line: arrow.line }
    }

    Rectangle {
        id: plate
        objectName: "plate"
        readonly property bool numbered: marked.mark.number > 0
        readonly property bool worded: words.text !== ""
        readonly property bool shown: worded || numbered

        visible: shown
        x: !marked.place ? 0 : marked.flip < 0 ? -marked.place.x - width : marked.place.x
        y: marked.place ? marked.place.y : 0
        width: row.width + (worded ? (numbered ? 18 : 24) : 8)
        height: Math.max(row.height + (worded ? 14 : 8), 32)
        color: Look.surface
        radius: theme.radius
        border.width: 2
        border.color: marked.ink

        Row {
            id: row
            x: plate.worded && !plate.numbered ? 12 : plate.worded ? 7 : 4
            anchors.verticalCenter: parent.verticalCenter
            spacing: 9
            LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft

            Rectangle {
                visible: plate.numbered
                anchors.verticalCenter: plate.worded ? undefined : parent.verticalCenter
                width: Math.max(24, number.implicitWidth + 10)
                height: 24
                radius: Math.max(0, theme.radius - 3)
                color: marked.ink

                Text {
                    id: number
                    anchors.centerIn: parent
                    text: Number(marked.mark.number || 0).toLocaleString(Qt.locale(), "f", 0)
                    color: marked.contrasting
                    font.pixelSize: Look.body
                    font.weight: Font.DemiBold
                }
            }
            Text {
                id: words
                visible: text !== ""
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(Math.ceil(measure.width) + 2, 300)
                text: marked.mark.label || ""
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                maximumLineCount: 6
                elide: Text.ElideRight
                color: Look.text
                font: measure.font
            }
        }
        TextMetrics {
            id: measure
            text: words.text
            font.pixelSize: Look.body
            font.weight: Font.Medium
        }
    }
}
