import QtQuick
import QtQuick.Templates as T

// One line to type in.
T.TextField {
    id: box

    implicitWidth: 240
    implicitHeight: 34
    leftPadding: 10
    rightPadding: 10
    verticalAlignment: TextInput.AlignVCenter
    horizontalAlignment: TextInput.AlignLeft
    font.pixelSize: Look.body
    color: Look.text
    selectionColor: Look.selected
    selectedTextColor: Look.readable(theme.foreground, Look.selected)
    selectByMouse: true
    Accessible.name: placeholderText

    // A caret that stands still costs nothing while nobody types.
    cursorDelegate: Rectangle {
        width: 2
        color: Look.accentText
        visible: box.activeFocus
    }

    background: Rectangle {
        radius: Look.smallRadius
        color: Look.surface
        border.width: box.activeFocus ? 2 : 1
        border.color: box.activeFocus ? Look.accentText : Look.edge
    }

    Words {
        anchors.fill: parent
        // Clear of the caret.
        anchors.leftMargin: box.leftPadding + (box.activeFocus ? 3 : 0)
        anchors.rightMargin: box.rightPadding
        verticalAlignment: Text.AlignVCenter
        visible: box.text === "" && box.preeditText === ""
        text: box.placeholderText
        font: box.font
        color: Look.quiet
    }
    TextMenu {
        anchors.fill: parent
        field: box
    }
}
