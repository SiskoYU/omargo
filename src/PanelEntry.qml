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
    // A click on the microphone keeps it on from then on, also without the panel.
    property bool staysOn: false
    property bool canSetUp: true
    property alias text: field.text
    // The button that is pointed at or has the keyboard, in words.
    readonly property string hint: talk.hovered || talk.visualFocus ? talk.text
                                 : gear.hovered || gear.visualFocus ? gear.text : ""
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

    onModeChanged: if (mode !== "listening") talk.latched = false

    Icon {
        Layout.alignment: Qt.AlignTop
        Layout.topMargin: 7
        Layout.rightMargin: 8
        name: entry.adding ? "plus" : "pointer"
        size: 18
        color: entry.adding ? Look.quiet : entry.mode === "typing" ? theme.accent : Look.edge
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
        live: entry.mode === "listening"
    }

    IconButton {
        id: talk
        objectName: "talk"
        // A short click leaves the microphone open until the next one; holding
        // the button down closes it on letting go.
        property bool latched: false
        property real since: 0

        Layout.alignment: Qt.AlignTop
        visible: entry.canTalk && entry.mode !== "transcribing"
        sign: "microphone"
        text: !entry.staysOn ? qsTr("Hold to talk")
            : assistant.listening ? qsTr("Stop listening") : qsTr("Click to keep listening, hold to say one thing")
        ink: assistant.listening ? Look.accentText : entry.mode === "listening" || hovered || visualFocus ? Look.text : Look.quiet

        function begin() {
            since = Date.now();
            latched = false;
            entry.talked();
        }

        onPressed: entry.mode === "listening" ? entry.finished() : begin()
        onReleased: letGo()
        // Also when the pointer has moved off it by then.
        onCanceled: letGo()

        function letGo() {
            if (since === 0)
                return;
            if (Date.now() - since > 350)
                entry.finished();
            else if (entry.staysOn)
                entry.kept();
            else
                latched = true;
            since = 0;
        }
        // From the keyboard there is no holding on to it. Enter is a click
        // already, see IconButton.
        Keys.onPressed: event => {
            if (event.key !== Qt.Key_Space)
                return;
            event.accepted = true;
            if (event.isAutoRepeat)
                return;
            if (entry.mode === "listening") {
                entry.finished();
            } else if (entry.staysOn) {
                entry.kept();
            } else {
                begin();
                latched = true;
                since = 0;
            }
        }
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
