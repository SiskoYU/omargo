import QtQuick
import QtQuick.Layouts

// What was asked and, while Omargo works on it, what it is doing.
RowLayout {
    id: head

    property bool working: false
    property bool paused: false
    // Omargo's pointer is out on the desktop, so only its outline is left here.
    property bool away: false
    // What was asked and answered: only the request, and a way to copy.
    property bool over: false
    // The button that is pointed at or has the keyboard, in words.
    readonly property string hint: copy.hovered || copy.visualFocus ? copy.text : ""
    property string request
    property string line
    signal more()
    signal stopped()
    signal resumed()
    signal copied()

    function focusResume() {
        resume.forceActiveFocus(Qt.TabFocusReason);
    }

    spacing: 12

    Icon {
        opacity: head.over ? 0 : 1
        name: head.paused ? "pause" : "pointer"
        size: 18
        hollow: head.away
        color: head.paused ? Look.text : theme.accent
    }
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 1

        Words {
            objectName: "request"
            Layout.fillWidth: true
            visible: text !== ""
            text: more.hovered || more.visualFocus ? more.text : head.request
            maximumLineCount: 1
            color: Look.quiet
            font.pixelSize: Look.small
        }
        Words {
            objectName: "line"
            Layout.fillWidth: true
            visible: text !== ""
            text: head.line
            // Why it waits is to be read to the end.
            maximumLineCount: head.paused ? 3 : 1
            font.weight: Font.Medium
        }
    }
    IconButton {
        id: copy
        objectName: "copy"
        visible: head.over
        sign: "copy"
        text: qsTr("Copy the answer")
        onClicked: head.copied()
    }
    IconButton {
        id: more
        objectName: "more"
        visible: head.working
        sign: "plus"
        text: qsTr("Add something to this")
        onClicked: head.more()
    }
    PushButton {
        id: resume
        objectName: "resume"
        visible: head.paused
        look: "main"
        text: qsTr("Go on")
        onClicked: head.resumed()
    }
    PushButton {
        objectName: "stop"
        visible: head.working || head.paused
        sign: "stop"
        text: qsTr("Stop")
        onClicked: head.stopped()
    }
}
