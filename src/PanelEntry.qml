import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// Where a request comes in, typed or spoken. The microphone button stays put
// through both, so that one press can hold it from the first word to the last.
RowLayout {
    id: entry

    // "typing", "listening" or "transcribing".
    property string mode: "typing"
    property string placeholder
    property string previous
    // More for a task that is under way, rather than a new request.
    property bool adding: false
    property bool canTalk: false
    property string sign: adding ? "plus" : "pointer"
    // A click on the microphone keeps it on from then on, also without the panel.
    property bool staysOn: false
    property bool canSetUp: true
    property alias text: field.text
    property alias caret: field.cursorPosition
    // The button that is pointed at or has the keyboard, in words.
    readonly property string hint: talk.hovered || talk.visualFocus ? talk.text
                                 : gear.hovered || gear.visualFocus ? gear.text : ""
    // Out of sight it has nothing to do with what is typed: that is for another window,
    // and Enter would send it to the AI.
    enabled: visible
    signal typed()
    signal sent(string text)
    signal scrolled(bool up)
    signal talked()
    signal finished()
    signal kept()
    signal settingsWanted()

    spacing: 4

    function focusField() {
        field.forceActiveFocus();
    }

    function add(text: string) {
        field.forceActiveFocus();
        field.insert(field.length, text);
        field.cursorPosition = field.length;
    }

    Icon {
        Layout.alignment: Qt.AlignTop
        Layout.topMargin: 7
        Layout.rightMargin: 8
        visible: entry.sign !== ""
        name: entry.sign
        size: 18
        color: entry.sign !== "pointer" ? Look.quiet : entry.mode === "typing" ? theme.accent : Look.edge
    }

    Flickable {
        id: scroller
        Layout.fillWidth: true
        Layout.minimumHeight: 32
        visible: entry.mode === "typing"
        implicitHeight: Math.min(field.implicitHeight, 132)
        contentWidth: width
        contentHeight: field.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        acceptedButtons: Qt.NoButton
        clip: true
        T.ScrollBar.vertical: ScrollLine {}

        T.TextArea.flickable: T.TextArea {
            id: field
            objectName: "field"
            implicitHeight: contentHeight + topPadding + bottomPadding
            topPadding: 6
            bottomPadding: 6
            rightPadding: 8
            wrapMode: TextEdit.Wrap
            horizontalAlignment: TextEdit.AlignLeft
            textFormat: TextEdit.PlainText
            selectByMouse: true
            color: Look.text
            selectionColor: Look.selected
            selectedTextColor: Look.readable(theme.foreground, Look.selected)
            font.pixelSize: Look.entry
            Accessible.name: entry.placeholder

            // A caret that stands still (see PanelWindow::setUp): a blinking
            // one would repaint the panel for as long as it is open.
            cursorDelegate: Rectangle {
                width: 2
                color: Look.accentText
                visible: field.activeFocus
            }

            onTextChanged: if (text !== "") entry.typed()

            Keys.onPressed: event => {
                const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter;
                if (enter && !(event.modifiers & Qt.ShiftModifier)) {
                    event.accepted = true;
                    if (!event.isAutoRepeat)
                        entry.sent(text.trim());
                } else if (event.key === Qt.Key_Up && text === "" && entry.previous !== "") {
                    event.accepted = true;
                    text = entry.previous;
                    cursorPosition = length;
                } else if (event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) {
                    event.accepted = true;
                    entry.scrolled(event.key === Qt.Key_PageUp);
                } else if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                    // Tab moves on, as in every other field, instead of
                    // putting a tab in the request.
                    event.accepted = true;
                    nextItemInFocusChain(event.key === Qt.Key_Tab).forceActiveFocus(Qt.TabFocusReason);
                }
            }

            Words {
                objectName: "placeholder"
                // Clear of the caret.
                anchors.left: parent.left
                anchors.leftMargin: 4
                anchors.right: parent.right
                anchors.rightMargin: field.rightPadding
                y: field.topPadding
                visible: field.text === "" && field.preeditText === ""
                text: entry.placeholder
                maximumLineCount: 1
                font: field.font
                color: Look.quiet
            }
        }
    }

    Words {
        objectName: "hearing"
        Layout.fillWidth: true
        Layout.minimumHeight: 32
        visible: entry.mode !== "typing"
        verticalAlignment: Text.AlignVCenter
        text: entry.mode === "transcribing" ? qsTr("Writing down what you said…")
            : talk.latched ? qsTr("Listening… click again to send") : qsTr("Listening… let go to send")
        font.pixelSize: Look.entry
    }
    VoiceWave {
        Layout.rightMargin: 8
        Layout.alignment: Qt.AlignVCenter
        visible: live
        live: entry.visible && entry.mode === "listening"
    }

    TalkButton {
        id: talk
        objectName: "talk"
        Layout.alignment: Qt.AlignTop
        visible: entry.canTalk && entry.mode !== "transcribing"
        hearing: entry.mode === "listening"
        staysOn: entry.staysOn
        onTalked: entry.talked()
        onFinished: entry.finished()
        onKept: entry.kept()
    }
    IconButton {
        id: gear
        objectName: "gear"
        Layout.alignment: Qt.AlignTop
        // It keeps its place, or the microphone would move from under the pointer.
        visible: entry.canSetUp || entry.mode === "listening"
        enabled: entry.mode === "typing"
        opacity: enabled ? 1 : 0
        sign: "gear"
        text: qsTr("Settings")
        onClicked: entry.settingsWanted()
    }
}
