import QtQuick
import QtQuick.Templates as T

// One of the AIs of a group: its name and how it stands. Pointed at, it shows
// what is under it, and chooses nothing.
T.Button {
    id: tab

    required property ProviderStanding stands
    property bool open: false
    // What the longest of its words take, whatever it says now, so that the
    // tabs keep their places while it is looked up.
    readonly property real needed: Math.ceil(Math.max(nameSize.advanceWidth(text), ...Object.values(stands.words).map(word => wordSize.advanceWidth(word) + 20))) + 2 * leftPadding

    implicitWidth: needed
    implicitHeight: lines.implicitHeight + 2 * Room.pick(9, 8, 8, 7)
    leftPadding: Room.pick(16, 14, 12, 10)
    rightPadding: leftPadding
    hoverEnabled: true
    text: stands.info.name || ""
    font.pixelSize: Room.controlSize
    font.weight: Font.Medium
    Accessible.role: Accessible.PageTab
    Accessible.selected: open
    Accessible.name: text + ", " + word.text

    Keys.onPressed: event => {
        if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
            return;
        event.accepted = true;
        if (!event.isAutoRepeat)
            click();
    }

    FontMetrics {
        id: nameSize
        font: tab.font
    }
    FontMetrics {
        id: wordSize
        font: word.font
    }

    background: Rectangle {
        color: tab.down ? Look.pressed : tab.hovered ? Look.hovered : tab.open ? Look.raised : Qt.alpha(Look.raised, 0)
        Rectangle {
            y: parent.height - height
            width: parent.width
            height: tab.open ? 2 : 1
            color: tab.open ? Look.accentText : Look.line
        }
        FocusRing {
            anchors.margins: 0
            visible: tab.visualFocus
        }
    }

    contentItem: Item {
        Column {
            id: lines
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width
            spacing: 2

            Words {
                width: parent.width
                text: tab.text
                maximumLineCount: 1
                font: tab.font
                color: tab.open || tab.hovered ? Look.text : Look.quiet
            }
            Item {
                width: parent.width
                height: word.height

                StandingSign {
                    id: sign
                    x: tab.mirrored ? parent.width - width : 0
                    anchors.verticalCenter: word.verticalCenter
                    name: tab.stands.sign
                }
                Words {
                    id: word
                    objectName: "standing"
                    readonly property real start: sign.name === "" ? 0 : sign.width + 6
                    x: tab.mirrored ? 0 : start
                    width: parent.width - start
                    text: tab.stands.word
                    maximumLineCount: 1
                    color: tab.stands.inUse ? Look.accentText : Look.quiet
                    font.pixelSize: Room.helpSize - 1
                }
            }
        }
    }
}
