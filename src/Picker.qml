import QtQuick
import QtQuick.Templates as T

// One of many, in a list that opens below, with a box to search in when the
// list is long.
T.Button {
    id: picker

    // {id, name, fits, note}
    property var choices: []
    property string value
    property string placeholder
    readonly property var chosen: choices.find(choice => choice.id === value) || null
    readonly property var matching: {
        const wanted = search.text.trim().toLowerCase();
        return wanted === "" ? choices
             : choices.filter(choice => (choice.name + " " + choice.id).toLowerCase().includes(wanted));
    }
    // As wide as what is in it, so that it doesn't change with what is picked. The
    // height is asked for to measure again when the text gets another size.
    readonly property real widest: metrics.height && Math.max(0, ...choices.map(choice => metrics.advanceWidth(choice.name || choice.id)))
    signal picked(string id)

    implicitWidth: Math.ceil(Math.max(120, Math.min(320, Math.max(widest, metrics.advanceWidth(text)) + 44)))
    implicitHeight: Room.controlHeight
    font.pixelSize: Room.controlSize
    leftPadding: 10
    rightPadding: 10
    hoverEnabled: true
    text: chosen ? chosen.name : value !== "" ? value : placeholder
    Accessible.role: Accessible.ComboBox
    onClicked: popup.open()

    Keys.onPressed: event => {
        if (![Qt.Key_Return, Qt.Key_Enter, Qt.Key_Down].includes(event.key))
            return;
        event.accepted = true;
        popup.open();
    }

    FontMetrics {
        id: metrics
        font: picker.font
    }

    background: Rectangle {
        radius: Look.smallRadius
        color: picker.hovered ? Look.hovered : Look.surface
        border.width: 1
        border.color: Look.edge
        FocusRing { visible: picker.visualFocus }
    }
    contentItem: Item {
        Words {
            anchors.left: parent.left
            anchors.right: arrow.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            text: picker.text
            font: picker.font
            maximumLineCount: 1
            color: picker.chosen || picker.value !== "" ? Look.text : Look.quiet
        }
        Icon {
            id: arrow
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            name: "down"
            size: 14
            color: Look.quiet
        }
    }

    T.Popup {
        id: popup
        objectName: "picks"
        y: picker.height + 4
        x: picker.mirrored ? 0 : picker.width - width
        width: Math.max(picker.width, Math.min(320, picker.widest + 60), picker.choices.some(choice => choice.note) ? 280 : 0)
        height: Math.min(list.contentHeight + (search.visible ? search.height + 6 : 0) + 2 * padding, 320)
        padding: 6
        margins: 8
        focus: true
        closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutside
        onAboutToShow: {
            search.text = "";
            list.currentIndex = Math.max(0, picker.choices.findIndex(choice => choice.id === picker.value));
        }
        onOpened: {
            (search.visible ? search : list).forceActiveFocus();
            list.positionViewAtIndex(list.currentIndex, ListView.Contain);
        }

        background: Rectangle {
            color: Look.surface
            radius: theme.radius
            border.width: 1
            border.color: Look.edge
        }

        contentItem: Item {
            LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft
            LayoutMirroring.childrenInherit: true

            function take(index: int) {
                const choice = picker.matching[index];
                if (!choice)
                    return;
                popup.close();
                picker.forceActiveFocus();
                picker.picked(choice.id);
            }

            Keys.onPressed: event => {
                if (event.key === Qt.Key_Down)
                    list.incrementCurrentIndex();
                else if (event.key === Qt.Key_Up)
                    list.decrementCurrentIndex();
                else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                    take(list.currentIndex);
                else
                    return;
                event.accepted = true;
            }

            TextBox {
                id: search
                anchors.left: parent.left
                anchors.right: parent.right
                visible: picker.choices.length > 8
                placeholderText: qsTr("Search")
                onTextChanged: list.currentIndex = 0
            }
            ListView {
                id: list
                objectName: "pickList"
                anchors.fill: parent
                anchors.topMargin: search.visible ? search.height + 6 : 0
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: picker.matching
                highlightMoveDuration: 0
                Accessible.role: Accessible.List
                T.ScrollBar.vertical: ScrollLine {}

                delegate: Rectangle {
                    id: row
                    required property var modelData
                    required property int index

                    width: ListView.view.width
                    height: lines.height + 14
                    radius: Look.smallRadius
                    color: ListView.isCurrentItem ? Look.hovered : Look.surface
                    Accessible.role: Accessible.ListItem
                    Accessible.name: [name.text, note.text].filter(text => text !== "").join(", ")
                    Accessible.selectable: true
                    Accessible.selected: tick.visible
                    Accessible.onPressAction: popup.contentItem.take(row.index)

                    Icon {
                        id: tick
                        anchors.left: parent.left
                        anchors.leftMargin: 8
                        anchors.verticalCenter: parent.verticalCenter
                        name: "check"
                        size: 14
                        visible: row.modelData.id === picker.value
                    }
                    Column {
                        id: lines
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 30
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 1

                        Words {
                            id: name
                            width: parent.width
                            text: row.modelData.name || row.modelData.id
                            font: picker.font
                            color: row.modelData.fits === false ? Look.quiet : Look.text
                        }
                        Words {
                            id: note
                            width: parent.width
                            visible: text !== ""
                            text: row.modelData.note || ""
                            color: Look.quiet
                            font.pixelSize: Room.helpSize - 1
                        }
                    }
                    HoverHandler { onHoveredChanged: if (hovered) list.currentIndex = row.index }
                    TapHandler { onTapped: popup.contentItem.take(row.index) }
                }
            }
        }
    }
}
