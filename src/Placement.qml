import QtQuick

// A small drawing of a desktop, with Omargo where it shows itself: "bar" under
// the desktop's own bar, with the windows moved down for it, "compact" over the
// windows, and "off" nowhere.
Item {
    id: placement

    property string kind
    // It is drawn on 192 by 100, as large as fits.
    readonly property real unit: Math.min(width / 192, height / 100)
    readonly property real edge: (width - 192 * unit) / 2
    // Where the windows begin, and Omargo itself.
    readonly property int windows: kind === "bar" ? 31 : 19
    readonly property point omargo: kind === "bar" ? Qt.point(5, 16) : Qt.point(48, 24)

    Rectangle {
        x: Math.round(placement.edge)
        width: Math.round(192 * placement.unit)
        height: Math.round(100 * placement.unit)
        color: Look.surface
        border.width: 1
        border.color: Look.line
    }
    // Rectangles, each with a color: x, y, width and height.
    Repeater {
        model: [
            // The desktop's bar.
            [Look.pressed, 0, 0, 192, 13],
            [Look.quiet, 6, 5, 4, 3], [Look.quiet, 13, 5, 4, 3], [Look.quiet, 20, 5, 4, 3], [Look.quiet, 83, 5, 26, 3],
            [Look.quiet, 168, 5, 4, 3], [Look.quiet, 175, 5, 4, 3], [Look.quiet, 182, 5, 4, 3]
        ].concat([
            // Two windows: one with a list beside a text, one with a chart.
            [Look.hovered, 5, 0, 112, 95 - windows], [Look.pressed, 5, 0, 22, 95 - windows], [Look.hovered, 122, 0, 65, 95 - windows],
            [Look.edge, 10, 7, 12, 3], [Look.edge, 10, 15, 9, 2], [Look.edge, 10, 21, 10, 2],
            [Look.edge, 34, 7, 28, 3], [Look.edge, 34, 17, 76, 2], [Look.edge, 34, 23, 60, 2],
            [Look.edge, 34, 29, 68, 2], [Look.edge, 34, 39, 74, 2], [Look.edge, 34, 45, 46, 2],
            [Look.edge, 128, 7, 18, 3], [Look.edge, 128, 15, 50, 2]
        ].map(([color, x, y, width, height]) => [color, x, windows + y, width, height]),
            [12, 9, 18, 12, 21, 15, 20].map((height, i) => [Look.edge, 130 + i * 7, 90 - height, 5, height]),
            // Omargo, with what somebody types.
            kind === "off" ? [] : [
                [theme.accent, 0, 0, 192 - 2 * omargo.x, 11], [theme.accentForeground, 4, 4, 4, 3],
                [theme.accentForeground, 12, 5, 36, 1.5], [theme.accentForeground, 51, 3, 1, 5]
            ].map(([color, x, y, width, height]) => [color, omargo.x + x, omargo.y + y, width, height]))

        Rectangle {
            required property var modelData
            // On whole pixels, or lines that are alike come out in different sizes.
            x: Math.round(placement.edge + modelData[1] * placement.unit)
            y: Math.round(modelData[2] * placement.unit)
            width: Math.max(1, Math.round(modelData[3] * placement.unit))
            height: Math.max(1, Math.round(modelData[4] * placement.unit))
            color: modelData[0]
        }
    }
}
