import QtQuick
import QtQuick.Layouts

// Something to run in a terminal, with a button to copy it. Omargo never runs it itself.
ColumnLayout {
    id: box

    property string command
    property real size: Room.helpSize

    spacing: 6

    Words {
        Layout.fillWidth: true
        text: qsTr("Run this in a terminal:")
        color: Look.quiet
        font.pixelSize: box.size
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 8

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Math.max(Room.controlHeight, line.implicitHeight + 16)
            color: Look.raised
            radius: Look.smallRadius

            TextEdit {
                id: line
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 10
                text: box.command
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.WrapAnywhere
                color: Look.text
                selectionColor: Look.selected
                selectedTextColor: Look.readable(theme.foreground, Look.selected)
                font.family: "monospace"
                font.pixelSize: box.size
                Accessible.name: text
            }
        }
        RoomButton {
            objectName: "copyCommand"
            sign: "copy"
            text: qsTr("Copy")
            onClicked: {
                line.selectAll();
                line.copy();
                line.deselect();
            }
        }
    }
}
