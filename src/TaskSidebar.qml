import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T
import "Signs.js" as Signs

// The task that is under way, with what was done for it: an ordinary window that
// the desktop puts beside the others, for who wants to follow along. It opens
// only when the user asks for it, and closing it changes nothing about the task.
//
// It is Omargo's own window, and it can have the keyboard while Omargo types for
// the user. So nothing in it has the keyboard by itself, and going to the field
// makes the task wait. The rest is in Assistant::Private::leaveSidebar().
Window {
    id: win

    // Made-up steps, for a look at it from Settings. Its buttons do nothing.
    property bool sample: false
    readonly property string state: sample ? "acting" : assistant.state
    // A task, and not something overheard that may not be for Omargo at all.
    readonly property bool underWay: assistant.busy && !["hidden", "ready", "hearing", "done", "problem"].includes(assistant.state)
    readonly property bool busy: sample || underWay
    readonly property bool working: !sample && (state === "thinking" || state === "acting")
    readonly property bool idle: !busy && state !== "done" && state !== "problem" && list.count === 0
    // There is something to say at the end. That it was stopped the last step says already.
    readonly property bool tells: state === "done" && !(assistant.progress.last === "stopped" && assistant.answer === qsTranslate("Assistant", "Stopped."))
    readonly property int margin: width < 360 ? 12 : 16
    // When it began to wait: the press on "Pause" has done that itself, because the
    // user took the mouse for it.
    property real pausedAt: 0
    // "Review" was pressed: the one question there is, is in the panel.
    signal reviewWanted()

    // The step in hand, or how things are: {sign, text, about}.
    readonly property var now: {
        if (sample)
            return { sign: "dots", text: qsTr("Click “New folder”"), about: "" };
        const first = assistant.stepCount === 0;
        const step = (first || state === "acting") && assistant.step !== "" ? assistant.step : first && assistant.answer !== "" ? qsTr("Answering…")
            : first ? (assistant.slow ? qsTr("Still thinking…") : qsTr("Thinking…"))
            : assistant.slow ? qsTr("Still looking at the screen…") : qsTr("Looking at the screen…");
        switch (state) {
        case "acting":
        case "thinking": return { sign: "dots", text: part || step, about: assistant.slow && state === "acting" ? qsTr("Still working on it…") : part !== "" ? step : "" };
        case "confirming": return { sign: "shield", text: qsTr("Needs your answer"), about: assistant.confirmation.title || "" };
        case "paused": return { sign: "pause", text: assistant.waitsFor || (assistant.toldToWait ? qsTr("Waiting for you") : qsTr("You used the mouse or keyboard")),
                                about: assistant.missesName ? qsTr("Say “Omargo, go on” to continue") : "" };
        case "listening": return { sign: "microphone", text: qsTr("Listening…"), about: "" };
        case "transcribing": return { sign: "microphone", text: qsTr("Writing down what you said…"), about: "" };
        case "problem": return { sign: "warning", text: assistant.problem.message || qsTr("Something went wrong."), about: "" };
        }
        return { sign: "", text: "", about: "" };
    }
    // Of the whole task, when the AI said what its parts are.
    readonly property var plan: busy && !sample && settings.showsNext ? assistant.plan : []
    readonly property string part: plan[assistant.planPart] || ""
    readonly property var next: !busy || !settings.showsNext ? [] : sample ? [qsTr("Name the folder"), qsTr("Move the photos into it")]
        : plan.length > 0 ? plan.slice(assistant.planPart + (state === "paused" ? 0 : 1)) : assistant.upcomingActions.slice(0, 2)

    objectName: "sidebar"
    // What the compositor calls it. Assistant knows it by this.
    title: "Omargo task"
    // Beside other windows Hyprland would make it half the screen: Aside keeps it at this.
    width: 380
    height: 660
    minimumWidth: 280
    minimumHeight: 240
    color: Look.surface

    function come(example: bool) {
        sample = example && !underWay;
        // Shown once more, a tiled window would fill the whole screen.
        if (!visible)
            show();
        raise();
        requestActivate();
    }

    function words(kind: string, what: string): string {
        switch (kind) {
        case "confirmed": return qsTr("You said yes to: %1").arg(what);
        case "declined": return qsTr("You said no to: %1").arg(what);
        case "unanswered": return qsTr("Not answered: %1").arg(what);
        // Of a task that was stopped it says what was asked.
        case "stopped": return what === "" || assistant.request.startsWith(what) ? qsTr("Stopped") : what;
        }
        return what;
    }

    // With the keyboard on nothing at all: a letter that Omargo types can't press
    // a button then, or end up in the field.
    function letGo() {
        content.forceActiveFocus();
    }

    function send() {
        const text = field.text.trim();
        if (sample || text === "")
            return;
        field.text = "";
        letGo();
        assistant.ask(text);
    }

    onStateChanged: if (state === "paused") pausedAt = Date.now()
    // By voice, or with "Go on", while the field had the keyboard.
    onWorkingChanged: if (working && field.focus) letGo()

    onUnderWayChanged: if (underWay) sample = false

    Shortcut { sequence: "Ctrl+W"; onActivated: win.close() }

    Item {
        id: content
        anchors.fill: parent
        LayoutMirroring.enabled: Application.layoutDirection === Qt.RightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            id: column
            anchors.horizontalCenter: parent.horizontalCenter
            y: win.margin
            // Lines stay short enough to read in a window over the whole screen.
            width: Math.min(parent.width - 2 * win.margin, 620)
            height: parent.height - 2 * win.margin
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: 5
                    spacing: 3

                    Words {
                        objectName: "example"
                        Layout.fillWidth: true
                        visible: win.sample
                        text: qsTr("Example task")
                        color: Look.accentText
                        font.pixelSize: Look.small
                        font.weight: Font.Medium
                    }
                    Words {
                        objectName: "heading"
                        Layout.fillWidth: true
                        text: !settings.showsRequest ? qsTr("Task") : win.sample ? qsTr("Make a folder for the photos of June") : assistant.request || qsTr("Task")
                        maximumLineCount: win.height < 420 ? 1 : 3
                        font.pixelSize: 17
                        font.weight: Font.DemiBold
                        Accessible.role: Accessible.Heading
                    }
                    Words {
                        objectName: "ai"
                        Layout.fillWidth: true
                        visible: settings.showsModel && text !== ""
                        text: {
                            const ai = providers.current;
                            const model = (ai.models || []).find(one => one.id === ai.model);
                            return [ai.name, model ? model.name : ai.model].filter(part => part).join(" · ");
                        }
                        maximumLineCount: 1
                        color: Look.quiet
                        font.pixelSize: Look.small
                    }
                }
                IconButton {
                    objectName: "close"
                    Layout.alignment: Qt.AlignTop
                    sign: "close"
                    text: qsTr("Close")
                    onClicked: win.close()
                }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 12
                implicitHeight: 1
                color: Look.line
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Words {
                    objectName: "nothing"
                    width: parent.width
                    y: 16
                    visible: win.idle
                    text: qsTr("Nothing is going on. When you ask for something, you see here what Omargo does for it.")
                    color: Look.quiet
                }

                ListView {
                    id: list
                    objectName: "steps"
                    // It goes along with the newest, until the user scrolls up.
                    property bool follows: true

                    function reach(y: real) {
                        contentY = Math.max(originY, Math.min(originY + contentHeight - height, y));
                        noticed();
                    }
                    function noticed() {
                        follows = contentY >= originY + contentHeight - height - 12;
                    }
                    // Going there can change how high it takes the rest to be, so only
                    // when it isn't there: otherwise this would never be over.
                    function goAlong() {
                        if (follows && Math.abs(originY + contentHeight - height - contentY) > 1 && contentHeight > height)
                            positionViewAtEnd();
                    }

                    // The ring around it has room beside the text.
                    anchors.fill: parent
                    visible: !win.idle
                    activeFocusOnTab: contentHeight > height || activeFocus
                    // It scrolls, and nothing in it is chosen.
                    currentIndex: -1
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    acceptedButtons: Qt.NoButton
                    model: win.sample ? example : assistant.progress
                    onMovementEnded: noticed()
                    onCountChanged: {
                        if (count === 0)
                            follows = true;
                        Qt.callLater(goAlong);
                    }
                    onContentHeightChanged: Qt.callLater(goAlong)
                    onHeightChanged: Qt.callLater(goAlong)
                    onWidthChanged: Qt.callLater(goAlong)
                    Keys.onPressed: event => {
                        const to = { [Qt.Key_Up]: contentY - 60, [Qt.Key_Down]: contentY + 60, [Qt.Key_PageUp]: contentY - height + 40,
                                     [Qt.Key_PageDown]: contentY + height - 40, [Qt.Key_Home]: originY, [Qt.Key_End]: originY + contentHeight }[event.key];
                        if (to === undefined)
                            return;
                        reach(to);
                        event.accepted = true;
                    }
                    T.ScrollBar.vertical: ScrollLine { onPressedChanged: if (!pressed) list.noticed() }

                    header: Item { height: 16 }
                    delegate: TaskStep {
                        required property string kind
                        required property string what
                        required property string app
                        required property var time
                        required property int index
                        readonly property bool done: kind === "step"

                        objectName: "step-" + index
                        width: list.width
                        // While it waits, the line of the step in hand says so.
                        visible: !(kind === "stopped" && win.state === "paused" && index === list.count - 1)
                        height: visible ? implicitHeight : 0
                        sign: Signs.of(kind, text === qsTr("Stopped"))
                        ink: done ? theme.colors.green || Look.inks.green : kind === "problem" ? theme.colors.yellow || Look.inks.yellow : Look.quiet
                        wordsInk: done ? Look.text : Look.quiet
                        text: win.words(kind, what)
                        about: [app, time ? new Date(time).toLocaleTimeString(Qt.locale(), Locale.ShortFormat) : ""].filter(part => part !== "").join(" · ")
                        leads: index < list.count - 1 || win.now.text !== "" || win.tells
                    }
                    footer: Column {
                        width: list.width

                        TaskStep {
                            objectName: "now"
                            width: parent.width
                            visible: text !== ""
                            current: true
                            sign: win.now.sign
                            ink: ["confirming", "problem"].includes(win.state) ? theme.colors.yellow || Look.inks.yellow : theme.accent
                            wordsInk: win.state === "problem" ? Look.text : Look.accentText
                            text: win.now.text
                            about: win.now.about
                            leads: win.next.length > 0
                        }
                        Repeater {
                            model: win.next
                            TaskStep {
                                required property string modelData
                                required property int index
                                objectName: "next-" + index
                                width: parent.width
                                sign: "clock"
                                wordsInk: Look.quiet
                                text: modelData
                                leads: index < win.next.length - 1
                            }
                        }
                        Item {
                            width: parent.width
                            height: answer.implicitHeight + 14
                            visible: win.tells

                            TaskStep {
                                width: parent.width
                                sign: "pointer"
                                ink: theme.accent
                                leads: false
                            }
                            PanelAnswer {
                                id: answer
                                objectName: "answerView"
                                anchors.left: parent.left
                                anchors.leftMargin: 36
                                anchors.right: parent.right
                                anchors.rightMargin: 12
                                y: 3
                                height: implicitHeight
                                // The list around it scrolls.
                                tallest: 100000
                                makesWay: false
                                answer: !parent.visible ? "" : assistant.answer !== "" ? assistant.answer : qsTr("Done.")
                            }
                        }
                    }
                }
                FocusRing {
                    anchors.margins: -4
                    visible: list.activeFocus
                }
            }

            ColumnLayout {
                objectName: "foot"
                Layout.fillWidth: true
                visible: win.busy || field.text !== ""
                spacing: 10

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: Look.line
                }
                Flow {
                    Layout.fillWidth: true
                    visible: win.busy
                    spacing: 8

                    PushButton {
                        id: pausing
                        objectName: "pause"
                        readonly property bool paused: win.state === "paused"
                        // When it was pressed, which is when it said what the user wants.
                        property real since: 0

                        // It keeps its place next to "Stop" while there is a question.
                        enabled: win.state !== "confirming"
                        look: paused ? "main" : "plain"
                        sign: paused ? "play" : "pause"
                        text: paused ? qsTr("Go on") : qsTr("Pause")
                        // Not only once it is let go: while the panel has the keyboard, the
                        // press makes it give that back, and then it never comes to a click.
                        onPressed: {
                            since = Date.now();
                            if (!paused && !win.sample)
                                assistant.pause();
                        }
                        onCanceled: since = 0
                        onClicked: {
                            const pressed = since || Date.now();
                            since = 0;
                            if (win.sample)
                                return;
                            if (paused && win.pausedAt < pressed - 300)
                                assistant.resume();
                            else
                                assistant.pause();
                        }
                    }
                    PushButton {
                        objectName: "stop"
                        sign: "stop"
                        text: qsTr("Stop")
                        ink: Look.stop
                        onPressed: if (win.underWay) assistant.stop()
                        // One of a screen reader doesn't begin with a press.
                        onClicked: if (win.underWay) assistant.stop()
                    }
                    PushButton {
                        objectName: "review"
                        visible: win.state === "confirming"
                        look: "main"
                        text: qsTr("Review")
                        onClicked: win.reviewWanted()
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    TextBox {
                        id: field
                        objectName: "instruction"
                        Layout.fillWidth: true
                        implicitWidth: 120
                        // The question has the keyboard then, and what is typed goes there.
                        enabled: win.state !== "confirming"
                        opacity: enabled ? 1 : 0.5
                        placeholderText: qsTr("Add something to this")
                        // What was on its way to the app when the user came here is no
                        // part of what they write.
                        readOnly: letters.running
                        onActiveFocusChanged: {
                            if (!activeFocus || !win.working)
                                return;
                            letters.restart();
                            assistant.pause();
                        }
                        onAccepted: win.send()
                        Keys.onEscapePressed: win.letGo()

                        Timer {
                            id: letters
                            interval: 120
                        }
                    }
                    IconButton {
                        objectName: "send"
                        enabled: field.enabled && field.text.trim() !== ""
                        sign: "send"
                        text: qsTr("Send")
                        onClicked: win.send()
                    }
                }
            }
        }
    }

    ListModel {
        id: example
        Component.onCompleted: append([{ kind: "step", what: qsTr("Open Files"), app: "", time: 0 },
                                       { kind: "step", what: qsTr("Click “Pictures”"), app: qsTr("Files"), time: 0 }])
    }
}
