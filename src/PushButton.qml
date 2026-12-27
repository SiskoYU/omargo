import QtQuick
import QtQuick.Templates as T

// A button with words on it. "main" is the one thing to do here and is filled
// with the accent, "plain" has an edge, and "quiet" is only its words.
T.Button {
    id: button

    property string look: "plain"
    property string sign
    readonly property color ink: look === "main" ? theme.accentForeground : look === "quiet" && !hovered ? Look.quiet : Look.text

    implicitWidth: Math.ceil(contentItem.implicitWidth) + leftPadding + rightPadding
    implicitHeight: Math.max(32, contentItem.implicitHeight + 12)
    leftPadding: look === "quiet" ? 8 : 14
    rightPadding: leftPadding
    hoverEnabled: true
    opacity: enabled ? 1 : 0.5
    font.pixelSize: Look.body
    font.weight: Font.Medium

    // Qt presses a button on Space only.
    Keys.onPressed: event => {
        if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
            return;
        event.accepted = true;
        if (!event.isAutoRepeat)
            click();
    }

    background: Rectangle {
        radius: Look.smallRadius
        color: button.look === "main"
               ? Look.mix(theme.accent, theme.accentForeground, button.down ? 0.2 : button.hovered ? 0.1 : 0)
               : button.down ? Look.pressed : button.hovered ? Look.hovered
               : button.look === "plain" ? Look.raised : Qt.alpha(Look.raised, 0)
        border.width: button.look === "plain" ? 1 : 0
        border.color: Look.edge
        Behavior on color { ColorAnimation { duration: 120 } }

        FocusRing { visible: button.visualFocus }
    }

    contentItem: Row {
        spacing: 8
        Icon {
            anchors.verticalCenter: parent.verticalCenter
            visible: button.sign !== ""
            name: button.sign
            size: 14
            color: button.ink
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: button.text
            font: button.font
            color: button.ink
        }
    }
}
