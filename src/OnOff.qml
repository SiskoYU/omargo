import QtQuick
import QtQuick.Templates as T

// A switch.
T.Switch {
    id: control

    implicitWidth: 40
    implicitHeight: 24
    hoverEnabled: true
    Accessible.name: text

    Keys.onPressed: event => {
        if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
            return;
        event.accepted = true;
        if (!event.isAutoRepeat)
            click();
    }

    background: Item {}
    contentItem: Item {}
    indicator: Rectangle {
        width: 40
        height: 24
        radius: Math.min(12, theme.radius)
        color: control.checked ? theme.accent : control.hovered ? Look.hovered : Look.raised
        border.width: control.checked ? 0 : 1
        border.color: Look.edge
        Behavior on color { ColorAnimation { duration: 120 } }

        Rectangle {
            readonly property bool atEnd: control.checked !== control.mirrored
            x: atEnd ? parent.width - width - 4 : 4
            y: 4
            width: 16
            height: 16
            radius: Math.min(8, theme.radius)
            color: control.checked ? theme.accentForeground : Look.quiet
            Behavior on x { NumberAnimation { duration: Look.quick; easing.type: Easing.OutCubic } }
        }
        FocusRing { visible: control.visualFocus }
    }
}
