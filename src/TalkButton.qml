import QtQuick

// The microphone to talk into. A short click leaves it open until the next one;
// holding the button down closes it on letting go.
IconButton {
    id: talk

    // It is open for one thing to say.
    property bool hearing: false
    // A click keeps it on from then on, also without the panel.
    property bool staysOn: false
    property bool latched: false
    property real since: 0
    signal talked()
    signal finished()
    signal kept()

    sign: "microphone"
    text: !staysOn ? qsTr("Hold to talk")
        : assistant.listening ? qsTr("Stop listening") : qsTr("Click to keep listening, hold to say one thing")
    ink: assistant.listening ? Look.accentText : hearing || hovered || visualFocus ? Look.text : Look.quiet

    onHearingChanged: if (!hearing) latched = false

    function begin() {
        since = Date.now();
        latched = false;
        talked();
    }

    onPressed: hearing ? finished() : begin()
    onReleased: letGo()
    // Also when the pointer has moved off it by then.
    onCanceled: letGo()

    function letGo() {
        if (since === 0)
            return;
        if (Date.now() - since > 350)
            finished();
        else if (staysOn)
            kept();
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
        if (hearing) {
            finished();
        } else if (staysOn) {
            kept();
        } else {
            begin();
            latched = true;
            since = 0;
        }
    }
}
