import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// Settings: an ordinary window with a short list of pages and the page itself.
// Where those go depends on how big the window is, see Room.
Window {
    id: win

    readonly property var sections: [
        { id: "ai", sign: "chip", text: qsTr("AI"), page: "SettingsAi.qml" },
        { id: "general", sign: "gear", text: qsTr("General"), page: "SettingsGeneral.qml" },
        { id: "privacy", sign: "safe", text: qsTr("Privacy"), page: "SettingsPrivacy.qml" },
        { id: "history", sign: "history", text: qsTr("History"), page: "SettingsHistory.qml" }
    ]
    property int section: 0
    // A letter typed in a field is that letter, not a shortcut.
    readonly property bool typing: activeFocusItem instanceof TextInput || activeFocusItem instanceof TextEdit
    property string trouble
    // Under General: once opened they stay that way, also after a look at another page.
    property bool moreSettings: false
    // Somebody wants to see how the window with the steps of a task looks.
    signal previewWanted()
    // And what Omargo does, once more.
    // Checks: only the page with what this PC has for it.
    signal welcomeWanted(bool checks)

    objectName: "settings"
    title: qsTr("Omargo settings")
    // With room for the names of the pages.
    width: 1024
    height: 720
    minimumWidth: 420
    minimumHeight: 360
    color: Look.surface

    function come() {
        show();
        raise();
        requestActivate();
    }

    function go(to: int) {
        section = (to + sections.length) % sections.length;
    }

    Binding { target: Room; property: "width"; value: win.width }
    Binding { target: Room; property: "height"; value: win.height }

    Connections {
        target: settings
        function onSaveFailed(message) { win.trouble = message; }
    }

    Shortcut { sequence: "Ctrl+W"; onActivated: win.close() }
    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: help.opened ? help.close() : help.open() }
    Shortcut {
        sequence: "Escape"
        onActivated: {
            // Out of a field first, so that a habit doesn't cost what was typed.
            if (win.typing)
                tabs.itemAt(win.section).forceActiveFocus(Qt.TabFocusReason);
            else
                win.close();
        }
    }
    // The quick help, which is below all the AIs.
    function showQuick() {
        section = 0;
        page.item.showQuick();
    }

    Shortcut { sequence: "Ctrl+Tab"; onActivated: win.go(win.section + 1) }
    Shortcut { sequence: "Ctrl+Shift+Tab"; onActivated: win.go(win.section - 1) }

    Item {
        id: content
        anchors.fill: parent
        LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        // The same things in every layout, only elsewhere: made again they
        // would lose what is typed, the focus and the place on a page.
        function at(x: real, wide: real): real {
            return LayoutMirroring.enabled ? width - x - wide : x;
        }

        Rectangle {
            id: side
            x: content.at(Room.start, width)
            width: Room.narrow ? parent.width : Room.rail
            height: Room.narrow ? Room.tabs : parent.height
            // In a big window it is one group with the page, on one background.
            color: Room.wide ? Look.surface : Look.raised
            // The names beside its icons lie over the page.
            z: 1

            Rectangle {
                x: Room.narrow || content.LayoutMirroring.enabled ? 0 : parent.width - 1
                y: Room.narrow ? parent.height - 1 : 0
                width: Room.narrow ? parent.width : 1
                height: Room.narrow ? 1 : parent.height
                color: Look.line
            }

            Row {
                id: brand
                anchors.left: parent.left
                anchors.leftMargin: Room.named ? list.edge + 9 : Math.round((parent.width - mark.width) / 2)
                y: Math.max(12, Room.top - 6)
                visible: !Room.narrow
                spacing: 9

                Mark {
                    id: mark
                    size: Room.named ? 24 : 26
                }
                Words {
                    objectName: "brand"
                    anchors.verticalCenter: parent.verticalCenter
                    visible: Room.named
                    // A name, in every language.
                    text: "Omargo"
                    font.pixelSize: Room.wide ? 22 : 20
                    font.weight: Font.DemiBold
                }
            }

            Grid {
                id: list
                readonly property int edge: Room.narrow ? 6 : Room.named ? 12 : 8
                readonly property int tabWidth: Room.narrow ? Math.floor((side.width - 2 * edge - showHelp.width - 4 * columnSpacing) / 4)
                                              : side.width - 2 * edge - (Room.wide ? 12 : 0)
                anchors.left: parent.left
                anchors.leftMargin: edge
                y: Room.narrow ? Math.round((parent.height - height) / 2) : brand.y + brand.height + Room.space(10, 24)
                columns: Room.narrow ? 4 : 1
                columnSpacing: 4
                rowSpacing: Room.space(2, 5)

                Repeater {
                    id: tabs
                    model: win.sections

                    T.Button {
                        id: tab
                        required property var modelData
                        required property int index
                        readonly property bool current: index === win.section
                        readonly property color ink: current ? Look.readable(theme.accent, Look.hovered) : hovered ? Look.text : Look.quiet

                        objectName: "section-" + modelData.id
                        width: list.tabWidth
                        height: Room.narrow ? side.height - 9 : Room.space(38, Room.wide ? 46 : 42)
                        text: modelData.text
                        hoverEnabled: true
                        focus: current
                        Accessible.role: Accessible.PageTab
                        Accessible.selected: current
                        onClicked: win.section = index
                        Keys.onPressed: event => {
                            const onward = content.LayoutMirroring.enabled ? -1 : 1;
                            const step = { [Qt.Key_Down]: 1, [Qt.Key_Up]: -1, [Qt.Key_Right]: Room.narrow ? onward : 0, [Qt.Key_Left]: Room.narrow ? -onward : 0 }[event.key];
                            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                                click();
                            } else if (step) {
                                win.go(index + step);
                                tabs.itemAt(win.section).forceActiveFocus(Qt.TabFocusReason);
                            } else {
                                return;
                            }
                            event.accepted = true;
                        }

                        background: Rectangle {
                            radius: Look.smallRadius
                            color: tab.current || tab.hovered ? Look.hovered : Qt.alpha(Look.hovered, 0)
                            Rectangle {
                                x: Room.narrow || !content.LayoutMirroring.enabled ? 0 : parent.width - width
                                y: Room.narrow ? parent.height - height : 0
                                width: Room.narrow ? parent.width : 2
                                height: Room.narrow ? 2 : parent.height
                                visible: tab.current
                                color: tab.ink
                            }
                            FocusRing {
                                anchors.margins: 0
                                visible: tab.visualFocus
                            }
                        }
                        contentItem: Item {
                            Icon {
                                id: sign
                                readonly property int start: Room.named ? 12 : (parent.width - width) / 2
                                x: content.LayoutMirroring.enabled ? parent.width - width - start : start
                                y: Room.narrow ? Math.round((parent.height - height - 3 - name.height) / 2) : (parent.height - height) / 2
                                name: tab.modelData.sign
                                size: Room.narrow ? 16 : 18
                                color: tab.ink
                            }
                            Words {
                                id: name
                                readonly property int start: Room.named ? 42 : 2
                                x: content.LayoutMirroring.enabled && Room.named ? 8 : start
                                y: Room.narrow ? sign.y + sign.height + 3 : (parent.height - height) / 2
                                width: parent.width - start - (Room.named ? 8 : 2)
                                visible: Room.named || Room.narrow
                                horizontalAlignment: Room.narrow ? Text.AlignHCenter : Text.AlignLeft
                                text: tab.text
                                maximumLineCount: 1
                                color: tab.ink
                                font.pixelSize: Room.narrow ? Look.small : Room.wide ? 16 : 15
                                font.weight: tab.current ? Font.Medium : Font.Normal
                            }
                        }

                        // With icons alone, the name of the one the keyboard or the mouse is on.
                        T.ToolTip {
                            objectName: "nameOf-" + tab.modelData.id
                            x: content.LayoutMirroring.enabled ? -width - 10 : tab.width + 10
                            y: Math.round((tab.height - height) / 2)
                            visible: !Room.named && !Room.narrow && (tab.visualFocus || tab.hovered)
                            closePolicy: T.Popup.NoAutoClose
                            implicitWidth: contentItem.implicitWidth + 20
                            implicitHeight: contentItem.implicitHeight + 12
                            padding: 6
                            leftPadding: 10
                            rightPadding: 10
                            text: tab.text
                            contentItem: Words {
                                text: tab.text
                                wrapMode: Text.NoWrap
                            }
                            background: Rectangle {
                                color: Look.raised
                                radius: Look.smallRadius
                                border.width: 1
                                border.color: Look.edge
                            }
                        }
                    }
                }
            }

            Column {
                id: keys
                objectName: "shortcutInRail"
                readonly property int floor: showHelp.y - 10
                anchors.left: parent.left
                anchors.leftMargin: list.edge + 9
                width: list.tabWidth - 18
                y: floor - height
                spacing: 8
                // Only where it doesn't get in the way of the list.
                visible: Room.named && floor - height > list.y + list.height + 12

                Words {
                    width: parent.width
                    text: qsTr("Shortcut")
                    color: Look.quiet
                    font.pixelSize: 13
                }
                KeyCaps {
                    x: content.LayoutMirroring.enabled ? parent.width - width : 0
                    width: Math.min(implicitWidth, parent.width)
                    keys: settings.shortcut
                }
            }

            PushButton {
                id: showHelp
                objectName: "showHelp"
                readonly property int start: Room.narrow ? side.width - width - list.edge : Room.named ? list.edge + 1 : Math.round((side.width - width) / 2)
                x: content.LayoutMirroring.enabled ? side.width - width - start : start
                y: Room.narrow ? Math.round((side.height - height) / 2) : side.height - height - Room.space(8, 18)
                // The question mark alone would be hard to hit.
                leftPadding: Math.max(8, (32 - contentItem.implicitWidth) / 2)
                look: "quiet"
                text: Room.named ? qsTr("All shortcuts") : "?"
                font.pixelSize: 13
                Accessible.name: qsTr("Shortcuts")
                onClicked: help.open()
            }
        }

        Loader {
            id: page
            objectName: "page"
            x: content.LayoutMirroring.enabled ? 0 : parent.width - width
            y: Room.tabs
            width: Room.narrow ? parent.width : parent.width - Room.start - Room.rail
            height: parent.height - y - (warning.visible ? warning.height : 0)
            source: win.sections[win.section].page
        }

        Rectangle {
            id: warning
            objectName: "trouble"
            visible: win.trouble !== ""
            x: page.x
            y: parent.height - height
            width: page.width
            height: notSaved.implicitHeight + Room.space(12, 24)
            color: Look.hovered

            Icon {
                id: notSavedSign
                x: content.LayoutMirroring.enabled ? parent.width - width - Room.margin : Room.margin
                anchors.verticalCenter: parent.verticalCenter
                name: "warning"
            }
            Words {
                id: notSaved
                x: content.LayoutMirroring.enabled ? notSavedSign.x - 10 - width : notSavedSign.x + notSavedSign.width + 10
                width: Room.across - notSavedSign.width - 10
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Your settings couldn't be saved: %1").arg(win.trouble)
                font.pixelSize: 13
            }
        }
    }

    T.Popup {
        id: help
        objectName: "help"
        parent: T.Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(440, win.width - 32)
        height: Math.min(implicitHeight, win.height - 32)
        implicitHeight: contentItem.implicitHeight + 2 * padding
        padding: 24
        // The scroll bar goes in the rest of the space beside the words.
        leftPadding: 12
        rightPadding: 12
        modal: true
        focus: true
        closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutside
        // Back to where it was, also from a button that isn't in the list of pages.
        property Item before: null
        onAboutToShow: before = win.activeFocusItem
        onClosed: if (before && before.visible) before.forceActiveFocus(Qt.TabFocusReason)
        T.Overlay.modal: Rectangle { color: Qt.alpha(Look.surface, 0.7) }
        background: Rectangle {
            color: Look.surface
            radius: theme.radius
            border.width: 1
            border.color: Look.edge
        }

        // More than fits in a low window scrolls, with the keys as well.
        contentItem: Flickable {
            id: scroller
            implicitHeight: shortcuts.implicitHeight
            contentWidth: width
            contentHeight: shortcuts.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            focus: true
            T.ScrollBar.vertical: ScrollLine {}
            Keys.onUpPressed: contentY = Math.max(0, contentY - 60)
            Keys.onDownPressed: contentY = Math.max(0, Math.min(contentHeight - height, contentY + 60))

            ColumnLayout {
                id: shortcuts
                x: 12
                width: scroller.width - 24
                spacing: 10
                LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft
                LayoutMirroring.childrenInherit: true

                Repeater {
                    model: [
                        { title: qsTr("Anywhere") },
                        { keys: settings.shortcut, what: settings.talking === "always" && voice.available ? qsTr("Listen, or stop listening; hold to say one thing") : qsTr("Open Omargo; hold to talk") },
                        { title: qsTr("In the panel") },
                        { keys: "Enter", what: qsTr("Send") },
                        { keys: "Shift+Enter", what: qsTr("Start a new line") },
                        { keys: "↑", what: qsTr("Bring back your last request") },
                        { keys: "Esc", what: qsTr("Stop, or close") },
                        { keys: "Ctrl+L", what: qsTr("Start over") },
                        { keys: "Ctrl+,", what: qsTr("Settings") },
                        { title: qsTr("In this window") },
                        { keys: "Ctrl+Tab", what: qsTr("Next section") },
                        { keys: "Ctrl+W", what: qsTr("Close") },
                        { keys: "?", what: qsTr("Show or hide the shortcuts") }
                    ]

                    RowLayout {
                        id: row
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        Layout.topMargin: modelData.title && index > 0 ? 10 : 0
                        spacing: 16

                        Words {
                            Layout.fillWidth: true
                            text: row.modelData.title || row.modelData.what
                            color: row.modelData.title ? Look.quiet : Look.text
                            font.pixelSize: row.modelData.title ? 13 : Look.body
                            font.weight: row.modelData.title ? Font.Medium : Font.Normal
                        }
                        KeyCaps {
                            visible: !row.modelData.title
                            keys: row.modelData.keys || ""
                        }
                    }
                }
            }
        }
    }
}
