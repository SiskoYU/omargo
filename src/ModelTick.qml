import QtQuick
import QtQuick.Templates as T

// One model that can take part in a comparison, to tick.
T.CheckBox {
    id: tick

    property string about

    implicitWidth: 240
    implicitHeight: words.implicitHeight + 2 * Room.pick(11, 10, 9, 8)
    leftPadding: Room.pick(16, 14, 12, 10)
    rightPadding: leftPadding
    hoverEnabled: true
    font.pixelSize: Room.controlSize
    Accessible.name: about === "" ? text : text + ", " + about

    Keys.onPressed: event => {
        if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
            return;
        event.accepted = true;
        if (!event.isAutoRepeat)
            click();
    }

    background: Rectangle {
        radius: Look.smallRadius
        color: tick.down ? Look.pressed : tick.hovered ? Look.hovered : tick.checked ? Look.raised : Look.surface
        border.width: 1
        border.color: tick.checked ? Look.accentText : Look.line
        Behavior on color { ColorAnimation { duration: 120 } }
        FocusRing { visible: tick.visualFocus }
    }
    contentItem: Item {
        Column {
            id: words
            x: tick.mirrored ? 0 : box.width + 12
            width: parent.width - box.width - 12
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2
            Words {
                width: parent.width
                text: tick.text
                font: tick.font
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            }
            Words {
                width: parent.width
                visible: tick.about !== ""
                text: tick.about
                color: Look.quiet
                font.pixelSize: Room.helpSize
            }
        }
        Rectangle {
            id: box
            x: tick.mirrored ? parent.width - width : 0
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            height: 16
            radius: Math.min(4, theme.radius)
            color: tick.checked ? theme.accent : "transparent"
            border.width: tick.checked ? 0 : 1.5
            border.color: Look.quiet
            Icon {
                anchors.centerIn: parent
                visible: tick.checked
                name: "check"
                size: 12
                color: theme.accentForeground
            }
        }
    }
    indicator: Item {}
}
