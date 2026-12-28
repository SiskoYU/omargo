import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// The question before a step that is hard to take back. "No" has the keyboard,
// and nothing answers in the first moments: the user may be halfway a word, or
// about to press Enter on something else.
ColumnLayout {
    id: question

    property var asked: ({})
    readonly property string kind: asked.kind || ""
    property bool armed: false
    property string shown
    // How much of the time to answer is left, 1 to 0, gliding from one second
    // to the next.
    property real remaining: 1
    property real allowed: 0
    signal answered(bool yes)

    readonly property var verbs: ({
        "send": qsTr("Send"),
        "publish": qsTr("Publish"),
        "delete": qsTr("Delete"),
        "pay": qsTr("Pay"),
        "install": qsTr("Install"),
        "credentials": qsTr("Fill it in"),
        "command": qsTr("Run it"),
        "close": qsTr("Close it"),
        "settings": qsTr("Change it")
    })

    spacing: 6

    Keys.onPressed: event => {
        const by = { [Qt.Key_Up]: -48, [Qt.Key_Down]: 48, [Qt.Key_PageUp]: 40 - reading.height,
                     [Qt.Key_PageDown]: reading.height - 40 }[event.key];
        if (by === undefined)
            return;
        reading.contentY = Math.max(0, Math.min(reading.contentHeight - reading.height, reading.contentY + by));
        event.accepted = true;
    }

    function answer(yes: bool) {
        if (armed)
            answered(yes);
    }

    // Counting down changes asked every second; only another question starts over.
    onAskedChanged: {
        const key = asked.title ? JSON.stringify([asked.title, asked.detail, asked.kind]) : "";
        if (key !== shown) {
            shown = key;
            armed = false;
            reading.contentY = 0;
            allowed = asked.seconds || 0;
            glide.stop();
            remaining = 1;
            if (key !== "") {
                arming.restart();
                no.forceActiveFocus(Qt.TabFocusReason);
            }
        }
        if (key !== "" && allowed > 0) {
            glide.to = Math.max(0, asked.seconds - 1) / allowed;
            glide.restart();
        }
    }

    NumberAnimation {
        id: glide
        target: question
        property: "remaining"
        duration: 1000
    }

    Timer {
        id: arming
        objectName: "arming"
        interval: 600
        onTriggered: question.armed = true
    }

    Words {
        objectName: "questionTitle"
        Layout.fillWidth: true
        text: question.asked.title || ""
        font.pixelSize: 17
        font.weight: Font.DemiBold
    }
    // All of it can be read, however long: what is out of sight is what
    // somebody would say yes to by mistake. Half a line at the edge shows that
    // there is more.
    Flickable {
        id: reading
        objectName: "questionReading"
        Layout.fillWidth: true
        implicitHeight: Math.min(detail.implicitHeight, 10.5 * detail.implicitHeight / Math.max(1, detail.lineCount))
        visible: detail.text !== ""
        contentWidth: width
        contentHeight: detail.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        acceptedButtons: Qt.NoButton
        clip: true
        T.ScrollBar.vertical: ScrollLine {}

        Words {
            id: detail
            objectName: "questionDetail"
            x: Application.layoutDirection === Qt.RightToLeft ? 12 : 0
            width: reading.width - 12
            text: question.asked.detail || ""
            color: Look.quiet
            lineHeight: 1.15
        }
    }
    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 10
        spacing: 8

        Words {
            Layout.fillWidth: true
            text: question.asked.note || qsTr("Without an answer, Omargo won't do it.")
            color: Look.quiet
            font.pixelSize: Look.small
        }
        PushButton {
            id: no
            objectName: "no"
            text: qsTr("No")
            KeyNavigation.right: yes
            onClicked: question.answer(false)
        }
        PushButton {
            id: yes
            objectName: "yes"
            text: question.verbs[question.kind] || qsTr("Yes, do it")
            KeyNavigation.left: no
            onClicked: question.answer(true)
        }
    }
}
