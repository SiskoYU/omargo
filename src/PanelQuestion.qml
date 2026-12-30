import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T

// The question before a step that is hard to take back. "No" has the keyboard,
// and nothing answers in the first moments: the user may be halfway a word, or
// about to press Enter on something else.
ColumnLayout {
    id: question

    property var asked: ({})
    property bool armed: false
    property string shown
    // How often somebody answered in a way that didn't count. What was wrong with it is
    // said where they look, in the colour of the question.
    readonly property int missed: asked.missed || 0
    readonly property color urgent: Look.readable(theme.colors.yellow || theme.accent, Look.surface)
    // It waits for the user, and only says so when that is nearly over: how much is left
    // of the last seconds, 1 to 0, gliding from one to the next.
    property real remaining: 1
    readonly property int lastSeconds: 30
    readonly property bool hurries: (asked.seconds || 0) > 0 && asked.seconds <= lastSeconds
    // All of it on one line, as wide as flatWidth, for a strip. Whoever sets this sees
    // to it that there is room: nothing of a question is ever cut off.
    property bool flat: false
    readonly property bool fitsOneLine: title.text.length + detail.text.length < 300 && !/[\n\r\v\f\u0085\u2028\u2029]/.test(title.text + detail.text + (asked.note || ""))
    readonly property real flatWidth: Math.ceil(Math.max(missed > 0 ? note.implicitWidth : asks.implicitWidth + (question.asked.note ? 10 + note.implicitWidth : 0),
                                                         flatTitle.implicitWidth + (flatDetail.text !== "" ? 14 + flatDetail.implicitWidth : 0)))
                                      + 24 + no.implicitWidth + 8 + yes.implicitWidth
    signal answered(bool yes)

    spacing: 6

    Keys.onPressed: event => {
        const by = { [Qt.Key_Up]: -48, [Qt.Key_Down]: 48, [Qt.Key_PageUp]: 40 - reading.height,
                     [Qt.Key_PageDown]: reading.height - 40 }[event.key];
        if (by === undefined || flat)
            return;
        reading.contentY = Math.max(0, Math.min(reading.contentHeight - reading.height, reading.contentY + by));
        event.accepted = true;
    }

    function focusNo() {
        no.forceActiveFocus(Qt.TabFocusReason);
        // It may have had the keyboard already, from a click.
        no.focusReason = Qt.TabFocusReason;
    }

    function answer(yes: bool) {
        if (armed)
            answered(yes);
    }

    // It moved to another place, where it has to be found and read again.
    onFlatChanged: {
        if (shown === "")
            return;
        armed = false;
        arming.restart();
        focusNo();
    }

    // Counting down changes asked every second; only another question starts over.
    onAskedChanged: {
        const key = asked.title ? JSON.stringify([asked.title, asked.detail, asked.kind]) : "";
        if (key !== shown) {
            shown = key;
            armed = false;
            reading.contentY = 0;
            glide.stop();
            remaining = 1;
            if (key !== "") {
                arming.restart();
                focusNo();
            }
        }
        if (key !== "" && hurries) {
            glide.to = Math.max(0, asked.seconds - 1) / lastSeconds;
            glide.restart();
        } else {
            glide.stop();
            remaining = 1;
        }
    }

    // Also when it says the same as the time before.
    onMissedChanged: if (missed > 0) again.restart()
    NumberAnimation {
        id: again
        targets: [note, below]
        property: "opacity"
        from: 0.2
        to: 1
        duration: 4 * Look.quick
        easing.type: Easing.OutCubic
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
        id: title
        objectName: "questionTitle"
        Layout.fillWidth: true
        visible: !question.flat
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
        visible: detail.text !== "" && !question.flat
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
        Layout.topMargin: question.flat ? 0 : 10
        spacing: 8

        GridLayout {
            Layout.fillWidth: true
            Layout.rightMargin: 16
            visible: question.flat
            columns: 2
            columnSpacing: 0
            rowSpacing: 1

            Words {
                id: asks
                visible: question.missed === 0
                text: qsTr("Omargo asks first")
                wrapMode: Text.NoWrap
                color: question.urgent
                font.pixelSize: Look.small
                font.weight: Font.Medium
            }
            Words {
                id: note
                objectName: "questionNote"
                Layout.fillWidth: true
                Layout.columnSpan: question.missed > 0 ? 2 : 1
                Layout.leftMargin: question.missed > 0 ? 0 : 10
                // The usual one is good to know. One of its own is a part of the question.
                visible: !!question.asked.note || asks.implicitWidth + 10 + implicitWidth + 24 + no.implicitWidth + 8 + yes.implicitWidth <= question.width
                text: question.asked.note || (question.hurries ? qsTr("Without an answer, Omargo won't do it.") : qsTr("Omargo waits for your answer."))
                wrapMode: Text.NoWrap
                color: question.missed > 0 ? question.urgent : Look.quiet
                font.pixelSize: Look.small
                font.weight: question.missed > 0 ? Font.Medium : Font.Normal
            }
            RowLayout {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                spacing: 14
                Words {
                    id: flatTitle
                    objectName: "flatTitle"
                    text: title.text
                    wrapMode: Text.NoWrap
                    font.pixelSize: Look.entry
                    font.weight: Font.DemiBold
                }
                Words {
                    id: flatDetail
                    objectName: "flatDetail"
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: detail.text
                    wrapMode: Text.NoWrap
                    color: Look.quiet
                }
            }
        }
        Words {
            id: below
            objectName: "questionNoteBelow"
            Layout.fillWidth: true
            visible: !question.flat
            text: note.text
            color: note.color
            font.pixelSize: Look.small
            font.weight: note.font.weight
        }
        PushButton {
            id: no
            objectName: "no"
            // In a question where "No" could be either, what it does.
            text: question.asked.no || qsTr("No")
            KeyNavigation.right: yes
            // Mostly the keyboard gets to the window only after the question did, and Qt
            // takes that for no reason to show where it is.
            onActiveFocusChanged: if (activeFocus && focusReason !== Qt.MouseFocusReason) focusReason = Qt.TabFocusReason
            onClicked: question.answer(false)
        }
        PushButton {
            id: yes
            objectName: "yes"
            // What it does, in the words of the question.
            text: question.asked.yes || qsTr("Yes, do it")
            KeyNavigation.left: no
            onClicked: question.answer(true)
        }
    }
}
