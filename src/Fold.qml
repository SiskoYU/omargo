import QtQuick
import QtQuick.Templates as T

// A line that opens and closes what is under it on a page of Settings.
T.Button {
    id: fold

    property bool open: false
    property string sign
    // A thin line above it, as a row has.
    property bool line: false
    readonly property int start: sign === "" ? 0 : Room.signSize + (Room.narrow ? 8 : 12)
    readonly property color ink: hovered || visualFocus ? Look.text : Look.quiet

    implicitWidth: start + Math.ceil(words.implicitWidth) + 12 + arrow.width
    implicitHeight: words.height + 2 * Math.max(8, Room.gap - 2)
    hoverEnabled: true
    font.pixelSize: Room.labelSize
    font.weight: Font.Medium
    Accessible.name: text
    // It is told as on or off, for want of a word for open.
    Accessible.checkable: true
    Accessible.checked: open

    Keys.onPressed: event => {
        if (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter)
            return;
        event.accepted = true;
        if (!event.isAutoRepeat)
            click();
    }

    background: Item {
        Rectangle {
            width: parent.width
            height: 1
            visible: fold.line
            color: Look.line
        }
        FocusRing {
            anchors.margins: 0
            anchors.topMargin: 5
            anchors.bottomMargin: 5
            visible: fold.visualFocus
        }
    }
    contentItem: Item {
        Icon {
            x: fold.mirrored ? parent.width - width : 0
            anchors.verticalCenter: parent.verticalCenter
            visible: fold.sign !== ""
            name: fold.sign
            size: Room.signSize
            color: fold.ink
        }
        Words {
            id: words
            x: fold.mirrored ? arrow.width + 12 : fold.start
            width: parent.width - fold.start - arrow.width - 12
            anchors.verticalCenter: parent.verticalCenter
            text: fold.text
            font: fold.font
            color: fold.ink
        }
        Icon {
            id: arrow
            x: fold.mirrored ? 0 : parent.width - width
            anchors.verticalCenter: parent.verticalCenter
            name: fold.open ? "up" : "down"
            size: 16
            color: fold.ink
        }
    }
}
