import QtQuick
import QtQuick.Layouts

// The panel as a small box over the windows, which gets out of the way while
// Omargo works.
Rectangle {
    id: box

    required property var panel
    readonly property int wanted: content.height + 2 * border.width
    property alias text: entry.text
    property alias caret: entry.caret

    function focusField() {
        entry.focusField();
    }
    function focusResume() {
        head.focusResume();
    }
    function focusNo() {
        question.focusNo();
    }

    anchors.horizontalCenter: parent.horizontalCenter
    y: panel.low ? panel.height - height : 0
    width: panel.boxWidth
    height: panel.boxHeight
    clip: true
    // Too little to colour a pixel, and enough not to be skipped.
    opacity: panel.warming ? 0.0015 : 1
    color: Look.surface
    radius: theme.radius
    // Like a window: the accent while the keyboard is here.
    border.width: 2
    border.color: assistant.wantsKeyboard && !panel.asking ? theme.accent : Look.edge

    // The keyboard comes back with a click, as it does for a window. On top,
    // because a field or a button keeps a click to itself; it goes on to them.
    Item {
        anchors.fill: parent
        z: 1
        TapHandler {
            enabled: panel.open && !assistant.wantsKeyboard
            onPressedChanged: {
                if (pressed)
                    assistant.show();
            }
        }
    }

    Behavior on width {
        enabled: panel.visible
        NumberAnimation { duration: Look.quick; easing.type: Easing.OutCubic }
    }
    Behavior on height {
        enabled: panel.visible
        NumberAnimation { duration: Look.quick; easing.type: Easing.OutCubic }
    }

    ColumnLayout {
        id: content
        // As wide as the box will be, so that no line wraps anew on the way.
        width: panel.boxWidth - 2 * box.border.width
        // On a small monitor the answer gives way, before the bottom is cut off.
        height: Math.min(implicitHeight, panel.height - 2 * box.border.width)
        anchors.horizontalCenter: parent.horizontalCenter
        y: box.border.width
        spacing: 0

        LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        Connections {
            target: box.panel
            function onStateChanged() {
                if (box.panel.visible && box.visible)
                    appear.restart();
            }
        }
        NumberAnimation {
            id: appear
            target: content
            property: "opacity"
            from: 0.3
            to: 1
            duration: Look.quick
        }

        PanelHearing {
            objectName: "hearingLine"
            Layout.fillWidth: true
            Layout.margins: 8
            Layout.leftMargin: 14
            visible: panel.hearing
            line: panel.hears
            onStopped: assistant.listen(false)
        }

        PanelHead {
            id: head
            objectName: "head"
            Layout.fillWidth: true
            Layout.margins: 10
            Layout.leftMargin: 14
            Layout.rightMargin: 12
            visible: panel.working || panel.state === "paused" || panel.state === "done"
            working: panel.working
            paused: panel.state === "paused"
            over: panel.state === "done"
            away: assistant.pointerVisible
            request: panel.state === "paused" && assistant.missesName ? qsTr("Say “Omargo, go on” to continue")
                : assistant.slow && panel.state === "acting" ? qsTr("Still working on it…") : assistant.request
            line: panel.working && panel.part !== "" ? qsTr("%1 of %2 · %3").arg(assistant.planPart + 1).arg(panel.plan.length).arg(panel.part) : panel.doing
            onMore: {
                panel.adding = true;
                // Whether the keyboard can be here now is the assistant's to say.
                assistant.show();
                entry.focusField();
            }
            onStopped: assistant.stop()
            onResumed: assistant.resume()
            onCopied: answer.copy()
        }

        PanelQuestion {
            id: question
            objectName: "question"
            Layout.fillWidth: true
            Layout.margins: 18
            visible: panel.asking
            asked: box.visible && panel.asking ? assistant.confirmation : ({})
            onAnswered: yes => assistant.confirm(yes)
        }

        PanelNotice {
            objectName: "notice"
            Layout.fillWidth: true
            Layout.margins: 16
            Layout.leftMargin: 14
            visible: panel.notice !== ""
            sign: panel.state === "problem" ? "warning" : "chip"
            title: panel.notice
            detail: panel.state === "problem" ? ""
                : qsTr("Pick one that runs on this PC, a subscription you have, or your own key.")
            action: panel.noticeAction
            onChosen: panel.help()
        }

        PanelAnswer {
            id: answer
            objectName: "answerView"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 44
            Layout.rightMargin: 8
            Layout.bottomMargin: 14
            visible: panel.state === "done" || panel.answering
            answer: !visible ? "" : assistant.answer !== "" ? assistant.answer : qsTr("Done.")
            tallest: Math.round((panel.monitor ? panel.monitor.height : 1000) * 0.4)
            onTyped: text => entry.add(text)
            onOpened: assistant.hide()
        }

        PushButton {
            id: clearing
            objectName: "clearMarks"
            Layout.leftMargin: 44
            Layout.topMargin: head.visible || panel.notice !== "" ? 0 : 14
            Layout.bottomMargin: 14
            // Marks stay when the panel closes, so also when it is opened again.
            visible: panel.open && assistant.marks.length > 0
            sign: "close"
            text: qsTr("Clear the marks")
            font.pixelSize: 13
            onClicked: assistant.clearMarks()
        }
        PushButton {
            id: awaiting
            objectName: "stopAwaiting"
            Layout.leftMargin: 44
            Layout.topMargin: head.visible || panel.notice !== "" || clearing.visible ? 0 : 14
            Layout.bottomMargin: 14
            visible: panel.open && assistant.awaited !== ""
            sign: "close"
            text: qsTr("Don't tell me about %1").arg(assistant.awaited)
            font.pixelSize: 13
            onClicked: assistant.stopAwaiting()
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            visible: entry.visible && panel.state !== "listening" && panel.state !== "transcribing"
                     && (panel.state !== "ready" || panel.notice !== "" || clearing.visible || awaiting.visible)
            color: Look.line
        }

        PanelEntry {
            id: entry
            objectName: "entry"
            Layout.fillWidth: true
            Layout.margins: 10
            Layout.leftMargin: 14
            Layout.bottomMargin: foot.visible ? 2 : 10
            visible: panel.open || panel.adding || panel.state === "listening" || panel.state === "transcribing"
            mode: panel.state === "listening" || panel.state === "transcribing" ? panel.state : "typing"
            placeholder: panel.adding ? qsTr("Add something to this") : qsTr("Ask, or tell me what to do")
            previous: panel.adding ? "" : panel.previous
            adding: panel.adding
            canTalk: voice.available && !panel.adding
            staysOn: settings.talking === "always"
            canSetUp: panel.open
            onTyped: panel.typed()
            onSent: text => panel.send(text)
            onScrolled: up => answer.scroll(up ? 40 - answer.height : answer.height - 40)
            onTalked: assistant.startListening()
            onFinished: assistant.finishListening()
            onKept: assistant.listen(!assistant.listening)
            onSettingsWanted: panel.openSettings()
        }

        // Which AI this goes to, and what a key would do right now.
        RowLayout {
            id: foot
            Layout.fillWidth: true
            Layout.leftMargin: 44
            Layout.rightMargin: 14
            Layout.bottomMargin: 10
            visible: panel.open && (ai.text !== "" || hint.text !== "")
            spacing: 12

            Words {
                id: ai
                objectName: "ai"
                Layout.fillWidth: true
                text: {
                    const ai = providers.current;
                    if (!ai.id)
                        return "";
                    if (ai.state !== "ready" && ai.state !== "checking")
                        return ai.name + " · " + ai.status;
                    return ai.leavesPc ? ai.name : ai.name + " · " + qsTr("on this PC");
                }
                color: Look.quiet
                font.pixelSize: Look.small
            }
            Words {
                id: hint
                objectName: "hint"
                text: answer.visible && answer.pointedAt !== "" ? answer.pointedAt
                    : head.visible && head.hint !== "" ? head.hint
                    : entry.hint !== "" ? entry.hint
                    : entry.text !== "" ? qsTr("Enter to send")
                    : panel.previous !== "" ? qsTr("↑ for your last request") : ""
                elide: Text.ElideMiddle
                Layout.maximumWidth: 320
                color: Look.quiet
                font.pixelSize: Look.small
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            visible: debugging.visible && !debugging.brief
            color: Look.line
        }
        PanelDebug {
            id: debugging
            objectName: "debugging"
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 8
            Layout.topMargin: brief ? 0 : 4
            Layout.bottomMargin: brief ? 10 : 4
            visible: debugLog.on
            brief: panel.slim || panel.hearing || panel.asking
            onOpened: assistant.hide()
        }
    }

    Thread {
        objectName: "thread"
        // The straight part of the edge, between round corners.
        anchors.left: parent.left
        anchors.leftMargin: theme.radius
        anchors.right: parent.right
        anchors.rightMargin: theme.radius
        running: panel.visible && (panel.working || panel.state === "transcribing")
        remaining: panel.asking && question.hurries ? question.remaining : -1
    }
}
