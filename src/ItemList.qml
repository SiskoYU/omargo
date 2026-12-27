import QtQuick
import QtQuick.Layouts

// A few things under each other, each with a cross to take it away:
// {text, about}.
Rectangle {
    id: list

    property var model: []
    signal removed(index: int)

    Layout.fillWidth: true
    implicitHeight: items.implicitHeight + 2
    color: Look.surface
    radius: theme.radius
    border.width: 1
    border.color: Look.line

    Column {
        id: items
        x: 1
        y: 1
        width: parent.width - 2

        Repeater {
            model: list.model

            Item {
                id: item
                required property var modelData
                required property int index
                width: items.width
                height: 38

                Rectangle {
                    width: parent.width
                    height: 1
                    visible: item.index > 0
                    color: Look.line
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 4
                    spacing: 8

                    Words {
                        Layout.fillWidth: true
                        text: item.modelData.text
                        maximumLineCount: 1
                        elide: Text.ElideMiddle
                    }
                    Words {
                        Layout.maximumWidth: item.width * 0.55
                        visible: text !== ""
                        text: item.modelData.about
                        maximumLineCount: 1
                        elide: Text.ElideMiddle
                        color: Look.quiet
                        font.pixelSize: 13
                    }
                    IconButton {
                        objectName: "remove-" + item.modelData.text
                        sign: "close"
                        text: qsTr("Remove %1").arg(item.modelData.text)
                        onClicked: list.removed(item.index)
                    }
                }
            }
        }
    }
}
