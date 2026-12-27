import QtQuick
import QtQuick.Layouts

// One setting: its name, what it means, and below that, or at the end of the
// line for something small, the control itself.
ColumnLayout {
    id: row

    property string title
    property string about
    property alias end: atEnd.data
    default property alias controls: below.data

    Layout.fillWidth: true
    spacing: 10

    RowLayout {
        Layout.fillWidth: true
        spacing: 24

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 3

            Words {
                Layout.fillWidth: true
                text: row.title
                font.weight: Font.Medium
            }
            Words {
                Layout.fillWidth: true
                visible: text !== ""
                text: row.about
                color: Look.quiet
                font.pixelSize: 13
                lineHeight: 1.15
            }
        }
        Item {
            id: atEnd
            visible: children.length > 0
            implicitWidth: childrenRect.width
            implicitHeight: childrenRect.height
        }
    }
    ColumnLayout {
        id: below
        Layout.fillWidth: true
        visible: children.length > 0
        spacing: 8
    }
}
