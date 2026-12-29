import QtQuick
import QtQuick.Layouts

// A few things under each other, each with a cross to take it away:
// {text, about}.
Rectangle {
    id: list

    property var model: []
    // Of a long list, how many are there until the user asks for the rest. 0 is all.
    property int few: 0
    property bool all: false
    readonly property bool folds: few > 0 && model.length > few + 2
    // Made again only when it says something else: any change of any setting comes
    // by here, and who is going through the list with the keyboard would lose their place.
    readonly property string shown: JSON.stringify(folds && !all ? model.slice(0, few) : model)
    signal removed(index: int)

    Layout.fillWidth: true
    implicitHeight: items.implicitHeight + 2
    color: Look.surface
    radius: theme.radius
    border.width: 1
    border.color: Look.line

    function take(index: int, why: int) {
        const cross = repeater.itemAt(index).cross, before = repeater.itemAt(0).cross.nextItemInFocusChain(false);
        const kept = cross.activeFocus;
        removed(index);
        // On to the one that took its place, or the last, or what is before the list.
        if (kept)
            (repeater.count > 0 ? repeater.itemAt(Math.min(index, repeater.count - 1)).cross : before).forceActiveFocus(why);
    }

    Column {
        id: items
        x: 1
        y: 1
        width: parent.width - 2

        Repeater {
            id: repeater
            model: JSON.parse(list.shown)

            Item {
                id: item
                required property var modelData
                required property int index
                property alias cross: cross
                width: items.width
                height: Math.max(38, words.implicitHeight + 14)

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

                    // Beside each other, or under each other where that would leave little of either.
                    GridLayout {
                        id: words
                        Layout.fillWidth: true
                        columns: Room.narrow ? 1 : 2
                        columnSpacing: 12
                        rowSpacing: 2

                        Words {
                            Layout.fillWidth: true
                            text: item.modelData.text
                            maximumLineCount: 1
                            elide: Text.ElideMiddle
                            font.pixelSize: Room.controlSize
                        }
                        Words {
                            Layout.fillWidth: Room.narrow
                            Layout.maximumWidth: Room.narrow ? Infinity : item.width * 0.55
                            visible: text !== ""
                            text: item.modelData.about
                            maximumLineCount: 1
                            elide: Text.ElideMiddle
                            color: Look.quiet
                            font.pixelSize: 13
                        }
                    }
                    IconButton {
                        id: cross
                        objectName: "remove-" + item.modelData.text
                        sign: "close"
                        text: qsTr("Remove %1").arg(item.modelData.text)
                        onClicked: list.take(item.index, focusReason)
                    }
                }
            }
        }
        PushButton {
            objectName: "showAll"
            x: list.LayoutMirroring.enabled ? parent.width - width - 6 : 6
            visible: list.folds
            look: "quiet"
            text: list.all ? qsTr("Show fewer") : qsTr("Show all %1").arg(list.model.length)
            font.pixelSize: 13
            onClicked: list.all = !list.all
        }
    }
}
