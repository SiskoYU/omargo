import QtQuick
import QtQuick.Layouts

// Shows the shortcut that opens Omargo, and listens for another one. Keys the
// desktop already uses never get here, which is just as well: they are taken.
// It is as wide as its first line; what is wrong goes below that.
ColumnLayout {
    id: field

    property bool recording: false
    property string objection

    readonly property var names: ({
        [Qt.Key_Space]: "SPACE", [Qt.Key_Return]: "RETURN", [Qt.Key_Enter]: "KP_ENTER", [Qt.Key_Tab]: "TAB",
        [Qt.Key_Backtab]: "TAB", [Qt.Key_Backspace]: "BACKSPACE",
        [Qt.Key_Delete]: "DELETE", [Qt.Key_Insert]: "INSERT", [Qt.Key_Home]: "HOME", [Qt.Key_End]: "END",
        [Qt.Key_PageUp]: "PRIOR", [Qt.Key_PageDown]: "NEXT", [Qt.Key_Print]: "PRINT", [Qt.Key_Pause]: "PAUSE",
        [Qt.Key_Up]: "UP", [Qt.Key_Down]: "DOWN", [Qt.Key_Left]: "LEFT", [Qt.Key_Right]: "RIGHT",
        [Qt.Key_Comma]: "COMMA", [Qt.Key_Period]: "PERIOD", [Qt.Key_Slash]: "SLASH", [Qt.Key_Backslash]: "BACKSLASH",
        [Qt.Key_Minus]: "MINUS", [Qt.Key_Equal]: "EQUAL", [Qt.Key_Semicolon]: "SEMICOLON",
        [Qt.Key_Apostrophe]: "APOSTROPHE", [Qt.Key_QuoteLeft]: "GRAVE",
        [Qt.Key_BracketLeft]: "BRACKETLEFT", [Qt.Key_BracketRight]: "BRACKETRIGHT"
    })

    spacing: 8

    function keyName(key: int): string {
        if (key >= Qt.Key_A && key <= Qt.Key_Z || key >= Qt.Key_0 && key <= Qt.Key_9)
            return String.fromCharCode(key);
        if (key >= Qt.Key_F1 && key <= Qt.Key_F24)
            return "F" + (key - Qt.Key_F1 + 1);
        return names[key] || "";
    }

    function isModifier(key: int): bool {
        return [Qt.Key_Shift, Qt.Key_Control, Qt.Key_Alt, Qt.Key_AltGr, Qt.Key_Meta, Qt.Key_Super_L, Qt.Key_Super_R].includes(key);
    }

    function take(key: int, pressed: int) {
        const modifiers = pressed & ~Qt.KeypadModifier;
        if (isModifier(key))
            return;
        if (key === Qt.Key_Escape && modifiers === Qt.NoModifier) {
            recording = false;
            return;
        }
        // To Hyprland the 5 on the keypad is another key than the one above the letters.
        const onKeypad = pressed & Qt.KeypadModifier && key >= Qt.Key_0 && key <= Qt.Key_9;
        const name = (onKeypad ? "KP_" : "") + keyName(key);
        const held = [[Qt.MetaModifier, "SUPER"], [Qt.ControlModifier, "CTRL"], [Qt.AltModifier, "ALT"], [Qt.ShiftModifier, "SHIFT"]]
            .filter(modifier => modifiers & modifier[0]).map(modifier => modifier[1]);
        if (name === "") {
            objection = qsTr("That key can't be used. Try another one.");
        } else if (!held.some(modifier => modifier !== "SHIFT") && !/^F\d/.test(name)) {
            objection = qsTr("Hold Super, Ctrl or Alt with it, or it would get in the way of typing.");
        } else {
            objection = "";
            if (shortcut.set(held.concat(name).join(" + ")))
                recording = false;
        }
    }

    onRecordingChanged: {
        objection = "";
        // What was wrong with another one says nothing about the one that
        // stays, so have a new look at that.
        if (!recording && shortcut.problem !== "")
            shortcut.set(settings.shortcut);
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.maximumWidth: field.recording ? 420 : implicitWidth
        spacing: 12

        KeyCaps {
            objectName: "shortcutKeys"
            Layout.fillWidth: true
            Layout.maximumWidth: implicitWidth
            visible: !field.recording
            keys: settings.shortcut
        }
        Rectangle {
            id: catcher
            objectName: "shortcutCatcher"
            visible: field.recording
            Layout.fillWidth: true
            implicitWidth: Math.ceil(prompt.implicitWidth) + 22
            implicitHeight: Math.max(Room.controlHeight, prompt.implicitHeight + 14)
            radius: Look.smallRadius
            color: Look.surface
            border.width: 2
            border.color: Look.accentText

            // Even the keys that are shortcuts of this window.
            Keys.onShortcutOverride: event => event.accepted = field.recording || event.isAutoRepeat
            Keys.onPressed: event => {
                event.accepted = field.recording || event.isAutoRepeat;
                if (field.recording && !event.isAutoRepeat)
                    field.take(event.key, event.modifiers);
            }
            // The button gets the keyboard back when the key is up again, or
            // that same key would press it.
            Keys.onReleased: event => {
                if (!field.recording && !event.isAutoRepeat && !field.isModifier(event.key))
                    change.forceActiveFocus(Qt.TabFocusReason);
            }
            onActiveFocusChanged: {
                if (activeFocus)
                    return;
                field.recording = false;
                if (focus)
                    change.forceActiveFocus(Qt.TabFocusReason);
            }

            Words {
                id: prompt
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: 10
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Press the keys you want…")
                font.pixelSize: Room.controlSize
            }
        }
        PushButton {
            id: change
            objectName: "changeShortcut"
            implicitHeight: Room.controlHeight
            font.pixelSize: Room.controlSize
            text: field.recording ? qsTr("Cancel") : qsTr("Change")
            focusPolicy: field.recording ? Qt.NoFocus : Qt.StrongFocus
            onClicked: {
                if (field.recording) {
                    forceActiveFocus(Qt.MouseFocusReason);
                } else {
                    field.recording = true;
                    catcher.forceActiveFocus();
                }
            }
        }
    }
    Words {
        objectName: "shortcutProblem"
        Layout.fillWidth: true
        Layout.preferredWidth: 0
        visible: text !== ""
        text: field.objection !== "" ? field.objection : shortcut.problem !== "" ? shortcut.problem
            : field.recording ? qsTr("If nothing happens, the desktop already uses that one.") : ""
        color: field.recording && field.objection === "" && shortcut.problem === "" ? Look.quiet : Look.text
        font.pixelSize: Room.helpSize
    }
}
