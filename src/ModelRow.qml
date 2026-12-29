import QtQuick
import QtQuick.Templates as T

// One model of an AI, with what there is to know about it and whether it is the
// chosen one. The arrows go past the others, and only Space, Enter or a click
// chooses: each choice is a setting.
T.RadioButton {
    id: row

    property string about
    property bool chosen: false
    // It is also the one that is used now.
    property bool used: false
    signal picked()
    signal stepped(int by)

    implicitWidth: 240
    implicitHeight: words.implicitHeight + 2 * Room.pick(13, 12, 11, 10)
    leftPadding: Room.pick(20, 16, 14, 12)
    rightPadding: leftPadding
    hoverEnabled: true
    checked: chosen
    autoExclusive: false
    font.pixelSize: Room.controlSize + (Room.wide ? 1 : 0)
    font.weight: Font.Medium
    Accessible.name: about === "" ? text : text + ", " + about
    onClicked: picked()
    // Clicking a radio button checks it by itself, which would cut it loose
    // from the setting it shows.
    onToggled: checked = Qt.binding(() => chosen)

    Keys.onPressed: event => {
        const step = { [Qt.Key_Down]: 1, [Qt.Key_Right]: mirrored ? -1 : 1, [Qt.Key_Up]: -1, [Qt.Key_Left]: mirrored ? 1 : -1 }[event.key];
        if (step !== undefined)
            stepped(step);
        else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && !event.isAutoRepeat)
            click();
        else if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
            return;
        event.accepted = true;
    }

    background: Rectangle {
        radius: Look.smallRadius
        color: row.down ? Look.pressed : row.hovered ? Look.hovered : row.checked ? Look.raised : Look.surface
        border.width: 1
        border.color: row.checked ? Look.accentText : Look.line
        Behavior on color { ColorAnimation { duration: 120 } }
        FocusRing { visible: row.visualFocus }
    }

    contentItem: Item {
        Column {
            id: words
            x: row.mirrored ? ring.width + 16 : 0
            width: parent.width - ring.width - 16
            anchors.verticalCenter: parent.verticalCenter
            spacing: 3

            Words {
                width: parent.width
                text: row.text
                font: row.font
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            }
            Item {
                width: parent.width
                height: facts.height
                visible: row.about !== ""

                Icon {
                    id: tick
                    x: row.mirrored ? parent.width - width : 0
                    y: Math.round((metrics.height - height) / 2)
                    visible: row.used
                    name: "check"
                    size: 14
                    color: Look.accentText
                }
                Words {
                    id: facts
                    readonly property int start: tick.visible ? 20 : 0
                    x: row.mirrored ? 0 : start
                    width: parent.width - start
                    text: row.about
                    color: Look.quiet
                    font.pixelSize: Room.helpSize
                }
                FontMetrics {
                    id: metrics
                    font: facts.font
                }
            }
        }
        Rectangle {
            id: ring
            x: row.mirrored ? 0 : parent.width - width
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            height: 16
            radius: 8
            color: "transparent"
            border.width: 1.5
            border.color: row.checked ? Look.accentText : Look.quiet
            Rectangle {
                anchors.centerIn: parent
                visible: row.checked
                width: 8
                height: 8
                radius: 4
                color: Look.accentText
            }
        }
    }
}
