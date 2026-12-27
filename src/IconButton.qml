import QtQuick
import QtQuick.Templates as T

// A button that is only a drawing. Its words are what a screen reader says,
// and what the panel's bottom line shows while it is pointed at.
T.Button {
    id: button

    required property string sign
    property color ink: hovered || visualFocus ? Look.text : Look.quiet

    implicitWidth: 32
    implicitHeight: 32
    hoverEnabled: true
    opacity: enabled ? 1 : 0.5
    display: T.AbstractButton.IconOnly
    Accessible.name: text

    Keys.onPressed: event => {
        if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
            return;
        event.accepted = true;
        if (!event.isAutoRepeat)
            click();
    }

    background: Rectangle {
        radius: Look.smallRadius
        color: button.down ? Look.pressed : button.hovered ? Look.hovered : Qt.alpha(Look.hovered, 0)
        Behavior on color { ColorAnimation { duration: 120 } }

        FocusRing {
            anchors.margins: 0
            visible: button.visualFocus
        }
    }

    contentItem: Item {
        Icon {
            anchors.centerIn: parent
            name: button.sign
            color: button.ink
        }
    }
}
