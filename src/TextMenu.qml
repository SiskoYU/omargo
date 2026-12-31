import QtQuick
import QtQuick.Templates as T

// What a field to type in offers at a right click. Goes inside the field.
Item {
    id: around

    required property Item field
    // Nobody copies what is shown as dots.
    readonly property bool isSecret: field.echoMode !== undefined && field.echoMode !== TextInput.Normal

    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: point => {
            around.field.forceActiveFocus(Qt.MouseFocusReason);
            menu.popup(around, point.position.x, point.position.y);
        }
    }

    component Entry: T.MenuItem {
        id: entry
        implicitWidth: Math.max(140, words.implicitWidth + 28)
        implicitHeight: 32
        font.pixelSize: Look.body
        contentItem: Words {
            id: words
            leftPadding: 14
            rightPadding: 14
            verticalAlignment: Text.AlignVCenter
            text: entry.text
            font: entry.font
            opacity: entry.enabled ? 1 : 0.45
        }
        background: Rectangle {
            radius: Look.smallRadius
            color: entry.highlighted && entry.enabled ? Look.selected : "transparent"
        }
    }

    T.Menu {
        id: menu
        objectName: "textMenu"
        implicitWidth: contentItem.implicitWidth + 2 * padding
        implicitHeight: contentItem.implicitHeight + 2 * padding
        padding: 4
        margins: 4
        closePolicy: T.Popup.CloseOnEscape | T.Popup.CloseOnPressOutside

        background: Rectangle {
            color: Look.surface
            radius: theme.radius
            border.width: 1
            border.color: Look.edge
        }
        contentItem: ListView {
            implicitWidth: 140
            implicitHeight: contentHeight
            interactive: false
            model: menu.contentModel
            currentIndex: menu.currentIndex
        }

        Entry {
            objectName: "menuPaste"
            text: qsTr("Paste")
            enabled: around.field.canPaste
            onTriggered: around.field.paste()
        }
        Entry {
            objectName: "menuCopy"
            text: qsTr("Copy")
            enabled: !around.isSecret && around.field.selectedText !== ""
            onTriggered: around.field.copy()
        }
        Entry {
            objectName: "menuCut"
            text: qsTr("Cut")
            enabled: !around.isSecret && !around.field.readOnly && around.field.selectedText !== ""
            onTriggered: around.field.cut()
        }
        Entry {
            objectName: "menuAll"
            text: qsTr("Select all")
            enabled: around.field.length > 0
            onTriggered: around.field.selectAll()
        }
    }
}
