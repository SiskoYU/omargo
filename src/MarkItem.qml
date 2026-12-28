import QtQuick
import QtQuick.Shapes
import "Marks.js" as Marks

// One mark on the desktop: a ring or a box around something, an arrow at it, or
// only a note, with its words on a plate of their own.
Item {
    id: item

    // {shape, color, x, y, width, height, label, number}, on this monitor.
    required property var mark
    // {side, x, y, width, height} of the label, once it has a place.
    property var place: null
    property bool fresh: true

    readonly property var around: Marks.outline(mark)
    readonly property size plateSize: Qt.size(plate.visible ? plate.width : 0, plate.visible ? plate.height : 0)
    readonly property color ink: Look.inks[mark.color] || theme.accent
    // Black or white, whichever that stands out from: with it, a line is seen on
    // every background.
    readonly property color contrasting: Look.inks[mark.color] ? Look.over(ink) : theme.accentForeground
    readonly property color casing: Qt.alpha(contrasting, 0.5)
    readonly property bool ring: mark.shape === "circle" || mark.shape === "box"

    anchors.fill: parent
    opacity: place ? 1 : 0

    NumberAnimation {
        running: item.fresh && item.place !== null
        target: item
        property: "opacity"
        from: 0
        to: 1
        duration: 160
        // Arranged anew halfway, it is no longer fresh, and still has to get there.
        alwaysRunToEnd: true
    }

    Rectangle {
        id: outer
        objectName: "ring"
        visible: item.ring
        x: item.around.x - 1.5
        y: item.around.y - 1.5
        width: item.around.width + 3
        height: item.around.height + 3
        color: "transparent"
        radius: item.mark.shape === "circle" ? height / 2 : theme.radius > 0 ? theme.radius + 1.5 : 0
        border.width: 6
        border.color: item.casing

        Rectangle {
            anchors.fill: parent
            anchors.margins: 1.5
            color: "transparent"
            radius: Math.max(0, outer.radius - 1.5)
            border.width: 3
            border.color: item.ink
        }

        // It closes in on what it marks, once.
        NumberAnimation on scale {
            running: item.fresh && item.ring && item.place !== null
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
        readonly property var line: visible ? Marks.arrow(item.place, item.around) : { from: Qt.point(0, 0), to: Qt.point(0, 0), bend: Qt.point(0, 0), one: Qt.point(0, 0), other: Qt.point(0, 0) }

        visible: item.mark.shape === "arrow" && item.place !== null
        preferredRendererType: Shape.CurveRenderer

        ArrowLine { strokeColor: item.casing; strokeWidth: 7; line: arrow.line }
        ArrowLine { strokeColor: item.ink; strokeWidth: 3.5; line: arrow.line }
    }

    Rectangle {
        id: plate
        objectName: "plate"
        readonly property bool numbered: item.mark.number > 0

        visible: words.text !== "" || numbered
        x: item.place ? item.place.x : 0
        y: item.place ? item.place.y : 0
        width: row.width + (words.visible ? (numbered ? 18 : 24) : 8)
        height: Math.max(row.height + (words.visible ? 14 : 8), 32)
        color: Look.surface
        radius: theme.radius
        border.width: 2
        border.color: item.ink

        Row {
            id: row
            x: words.visible && !plate.numbered ? 12 : words.visible ? 7 : 4
            anchors.verticalCenter: parent.verticalCenter
            spacing: 9
            LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft

            Rectangle {
                visible: plate.numbered
                anchors.verticalCenter: words.visible ? undefined : parent.verticalCenter
                width: Math.max(24, number.implicitWidth + 10)
                height: 24
                radius: Math.max(0, theme.radius - 3)
                color: item.ink

                Text {
                    id: number
                    anchors.centerIn: parent
                    text: Number(item.mark.number || 0).toLocaleString(Qt.locale(), "f", 0)
                    color: item.contrasting
                    font.pixelSize: Look.body
                    font.weight: Font.DemiBold
                }
            }
            Text {
                id: words
                visible: text !== ""
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(Math.ceil(measure.width) + 2, 300)
                text: item.mark.label || ""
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
