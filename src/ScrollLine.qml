import QtQuick
import QtQuick.Templates as T

// A thin scroll bar, there only when there is more than fits.
T.ScrollBar {
    id: bar

    implicitWidth: 8
    implicitHeight: 8
    padding: 2
    minimumSize: 0.1
    policy: T.ScrollBar.AsNeeded
    visible: size < 1

    contentItem: Rectangle {
        implicitWidth: 4
        implicitHeight: 4
        radius: Math.min(2, theme.radius)
        color: bar.pressed || bar.hovered ? Look.quiet : Look.edge
    }
}
