import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// Settings: an ordinary window, a short list on the left and the page on the right.
Window {
    id: win

    readonly property var sections: [
        { id: "ai", sign: "chip", text: qsTr("AI"), page: "SettingsAi.qml" },
        { id: "general", sign: "gear", text: qsTr("General"), page: "SettingsGeneral.qml" },
        { id: "privacy", sign: "shield", text: qsTr("Privacy"), page: "SettingsPrivacy.qml" },
        { id: "history", sign: "clock", text: qsTr("History"), page: "SettingsHistory.qml" }
    ]
    property int section: 0
    readonly property bool roomy: width >= 640
    // A letter typed in a field is that letter, not a shortcut.
    readonly property bool typing: activeFocusItem instanceof TextInput || activeFocusItem instanceof TextEdit
    property string trouble

    objectName: "settings"
    title: qsTr("Omargo settings")
    width: 880
    height: 660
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
    Shortcut { sequence: "Ctrl+Tab"; onActivated: win.go(win.section + 1) }
    Shortcut { sequence: "Ctrl+Shift+Tab"; onActivated: win.go(win.section - 1) }

    Item {
        id: content
        anchors.fill: parent
        LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        Rectangle {
            id: side
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: win.roomy ? 200 : 60
            color: Look.raised

            Column {
                id: list
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 12
                anchors.topMargin: 20
                spacing: 4

                Repeater {
                    id: tabs
                    model: win.sections

                    T.Button {
                        id: tab
                        required property var modelData
                        required property int index
                        readonly property bool current: index === win.section

                        objectName: "section-" + modelData.id
                        width: list.width
                        height: 38
                        text: modelData.text
                        hoverEnabled: true
                        focus: current
                        Accessible.role: Accessible.PageTab
                        Accessible.selected: current
                        onClicked: win.section = index
                        Keys.onPressed: event => {
                            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                                click();
                            } else if (event.key === Qt.Key_Down || event.key === Qt.Key_Up) {
                                win.go(index + (event.key === Qt.Key_Down ? 1 : -1));
                                tabs.itemAt(win.section).forceActiveFocus(Qt.TabFocusReason);
                            } else {
                                return;
                            }
                            event.accepted = true;
                        }

                        background: Rectangle {
                            radius: Look.smallRadius
                            color: tab.current ? Look.pressed : tab.hovered ? Look.hovered : Look.raised
                            FocusRing {
                                anchors.margins: 0
                                visible: tab.visualFocus
                            }
                        }
                        contentItem: Item {
                            Icon {
                                id: sign
                                x: win.roomy ? (content.LayoutMirroring.enabled ? parent.width - width - 10 : 10) : (parent.width - width) / 2
                                anchors.verticalCenter: parent.verticalCenter
                                name: tab.modelData.sign
                                color: tab.current ? Look.text : Look.quiet
                            }
                            Words {
                                anchors.left: parent.left
                                anchors.leftMargin: 38
                                anchors.right: parent.right
                                anchors.rightMargin: 8
                                anchors.verticalCenter: parent.verticalCenter
                                visible: win.roomy
                                text: tab.text
                                color: tab.current ? Look.text : Look.quiet
                                font.weight: tab.current ? Font.Medium : Font.Normal
                            }
                        }
                    }
                }
            }

            PushButton {
                objectName: "showHelp"
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.margins: 12
                look: "quiet"
                text: win.roomy ? qsTr("? for shortcuts") : "?"
                font.pixelSize: Look.small
                Accessible.name: qsTr("Shortcuts")
                onClicked: help.open()
            }
        }

        Loader {
            id: page
            objectName: "page"
            anchors.left: side.right
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: warning.visible ? warning.top : parent.bottom
            source: win.sections[win.section].page
        }

        Rectangle {
            id: warning
            objectName: "trouble"
            visible: win.trouble !== ""
            anchors.left: side.right
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: notSaved.implicitHeight + 24
            color: Look.hovered

            Words {
                id: notSaved
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: 28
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
        width: Math.min(420, win.width - 32)
        height: Math.min(implicitHeight, win.height - 32)
        implicitHeight: contentItem.implicitHeight + 2 * padding
        padding: 24
        // The scroll bar goes in the rest of the space beside the words.
        leftPadding: 12
        rightPadding: 12
        modal: true
        focus: true
        closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutside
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
