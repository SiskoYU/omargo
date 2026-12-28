import QtQuick
import QtQuick.Layouts
import org.kde.layershell 1.0 as LayerShell
import "Marks.js" as Marks

// The panel under the bar: where a request comes in, what Omargo is doing with
// it, and the answer. It decides nothing itself: the assistant's state picks
// what is shown, and every click goes back to the assistant.
Window {
    id: panel

    signal settingsWanted()

    readonly property string state: assistant.state === "hidden" ? "ready" : assistant.state
    readonly property bool working: state === "thinking" || state === "acting"
    // Only a plain question is answered while it is written. In a task, what
    // the AI says between steps would make the panel jump.
    readonly property bool answering: state === "thinking" && assistant.stepCount === 0 && assistant.answer !== ""
    readonly property bool asking: state === "confirming"
    readonly property bool lacksAi: !providers.current.id
    // Open to a new request, rather than busy with one.
    readonly property bool open: state === "ready" || state === "done" || state === "problem"
    // The user wants to say more about the task that is under way.
    property bool adding: false
    // The first letter typed after opening gets the assistant started.
    property bool prepared: false
    // Drawn once without showing it: see warmUp().
    property bool warming: false
    // The monitor to be on, and the one it was put on. The window's own screen
    // can't tell: after hiding, it goes back to the first one by itself.
    property var monitor: Application.screens[0]
    property string shownOn
    // At the bottom of the monitor, because something to point at is where the
    // panel would be. It stays there until the panel closes.
    property bool low: false
    // The last request, for the Up key; startOver() forgets it.
    property string previous

    // While Omargo works on the desktop the panel keeps out of the way.
    readonly property bool slim: (working && !answering || state === "paused") && !adding
    readonly property bool hearing: state === "hearing"
    readonly property int boxWidth: hearing ? Math.min(320, width) : slim ? Math.min(460, width) : width
    readonly property int boxHeight: content.height + 2 * box.border.width
    // Where the box is going, not where it is on its way there.
    readonly property rect boxTarget: Qt.rect(Math.round((width - boxWidth) / 2), low ? height - boxHeight : 0, boxWidth, boxHeight)
    readonly property int margin: 10

    readonly property string notice: state === "problem" ? assistant.problem.message || qsTr("Something went wrong.")
                                   : state === "ready" && lacksAi ? qsTr("Omargo has no AI to work with yet") : ""
    readonly property string noticeAction: {
        const action = state === "problem" ? assistant.problem.action || "" : lacksAi ? "choose" : "";
        return { "choose": qsTr("Choose an AI"), "settings": qsTr("Open settings"), "retry": qsTr("Try again"),
                 "repair": qsTr("Repair it") }[action] || "";
    }

    objectName: "panel"
    title: "Omargo"
    flags: Qt.FramelessWindowHint
    color: "transparent"
    width: Math.min(560, monitor ? monitor.width - 16 : 560)
    // One size for every state: a surface that changed size on every frame of
    // an animation would stutter. What isn't drawn on lets clicks through.
    height: monitor ? Math.min(monitor.height - 80, Math.round(monitor.height * 0.4) + 320) : 640
    visible: false

    LayerShell.Window.scope: "omargo-panel"
    LayerShell.Window.layer: LayerShell.Window.LayerOverlay
    LayerShell.Window.anchors: panel.low ? LayerShell.Window.AnchorBottom : LayerShell.Window.AnchorTop
    LayerShell.Window.margins.top: panel.margin
    LayerShell.Window.margins.bottom: panel.margin
    LayerShell.Window.exclusionZone: 0
    LayerShell.Window.keyboardInteractivity: assistant.wantsKeyboard ? LayerShell.Window.KeyboardInteractivityExclusive
                                                                     : LayerShell.Window.KeyboardInteractivityNone

    // A layer surface keeps the monitor it was made on, so moving to another
    // one takes hiding it first.
    function settle() {
        if (warming)
            visible = warming = false;
        const wanted = assistant.shown;
        const named = name => Application.screens.find(screen => screen.name === name);
        monitor = named(assistant.screen) || named(shownOn) || Application.screens[0];
        if (visible && (!wanted || (monitor && monitor.name !== shownOn)))
            visible = false;
        if (!wanted)
            low = false;
        if (!wanted || visible)
            return;
        place();
        prepared = false;
        adding = false;
        visible = true;
        panelWindow.locate(panel, "omargo-panel", margin, low);
        focusRight();
    }

    function place() {
        if (!monitor)
            return;
        screen = monitor;
        // Qt picks the monitor by these as well, see Overlay.qml.
        x = monitor.virtualX;
        y = monitor.virtualY;
        shownOn = monitor.name;
    }

    // About where the box is once it says that it is done.
    function dodge() {
        // A note is only a spot, without a size.
        const things = assistant.marks.map(mark => ({ x: mark.x, y: mark.y, width: mark.width || 1, height: mark.height || 1 }));
        const covers = low => things.some(thing => Marks.overlap(thing, {
            x: panelWindow.position.x, y: low ? monitor.virtualY + monitor.height - 220 : monitor.virtualY, width: width, height: 220
        }));
        if (!visible || warming || !monitor || !covers(low) || covers(!low))
            return;
        visible = false;
        low = !low;
        settle();
    }

    // The first time costs a graphics context, shaders and letters, and takes
    // some 200 ms. Have that behind us before the user asks for the panel.
    function warmUp() {
        if (visible || assistant.shown)
            return;
        place();
        warming = true;
        visible = true;
    }

    function focusRight() {
        if (!assistant.wantsKeyboard)
            return;
        if (state === "paused")
            head.focusResume();
        else if (open || adding)
            entry.focusField();
    }

    function shape() {
        panelWindow.setInput(panel, boxTarget, assistant.clickThrough || warming);
        assistant.setPanelBox(visible && !warming ? Qt.rect(panelWindow.position.x + boxTarget.x, panelWindow.position.y + boxTarget.y,
                                                boxTarget.width, boxTarget.height) : Qt.rect(0, 0, 0, 0));
    }

    function send(text: string) {
        if (text === "") {
            // Enter on nothing takes what is offered.
            if (noticeAction !== "")
                help();
            return;
        }
        adding = false;
        entry.text = "";
        assistant.ask(text);
    }

    function help() {
        const action = state === "problem" ? assistant.problem.action : "settings";
        if (action === "retry")
            assistant.retry();
        else if (action === "repair")
            assistant.repair();
        else
            openSettings();
    }

    // The panel holds the keyboard and lies over every window, so it goes.
    function openSettings() {
        assistant.hide();
        settingsWanted();
    }

    function startOver() {
        entry.text = "";
        previous = "";
        assistant.startOver();
    }

    onBoxTargetChanged: shape()
    onVisibleChanged: shape()
    onFrameSwapped: if (warming) Qt.callLater(settle)
    onStateChanged: {
        if (!working && state !== "paused")
            adding = false;
        if (visible)
            appear.restart();
        Qt.callLater(focusRight);
    }
    Component.onCompleted: settle()

    Connections {
        target: assistant
        function onStateChanged() { panel.settle(); }
        function onShownChanged() { panel.settle(); }
        function onScreenChanged() { panel.settle(); }
        function onClickThroughChanged() { panel.shape(); }
        function onMarksChanged() { panel.dodge(); }
        function onRequestChanged() {
            if (assistant.request !== "")
                panel.previous = assistant.request;
        }
        function onWantsKeyboardChanged() {
            // The compositor hears of it with the next frame, so ask for one.
            panel.update();
            panel.focusRight();
        }
    }
    Connections {
        target: Application
        function onScreensChanged() { panel.settle(); }
    }
    Binding {
        target: assistant
        property: "draft"
        value: entry.text !== ""
    }
    Connections {
        target: panelWindow
        function onPositionChanged() { panel.shape(); }
    }

    Shortcut {
        sequence: "Escape"
        onActivated: assistant.busy ? assistant.stop() : assistant.hide()
    }
    Shortcut {
        sequence: "Ctrl+L"
        onActivated: panel.startOver()
    }
    Shortcut {
        sequence: "Ctrl+,"
        onActivated: panel.openSettings()
    }
    Shortcut {
        sequences: ["Return", "Enter"]
        enabled: panel.state === "listening"
        onActivated: assistant.finishListening()
    }

    Rectangle {
        id: box
        objectName: "box"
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
                request: assistant.slow && panel.state === "acting" ? qsTr("Still working on it…") : assistant.request
                line: panel.state === "paused" ? qsTr("You took over")
                    : panel.state === "acting" && assistant.step !== "" ? assistant.step
                    : !panel.working ? ""
                    : panel.answering ? qsTr("Answering…")
                    : assistant.slow ? qsTr("Still working on it…") : qsTr("Thinking…")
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
                asked: panel.asking ? assistant.confirmation : ({})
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

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                visible: entry.visible && panel.state !== "listening" && panel.state !== "transcribing"
                         && (panel.state !== "ready" || panel.notice !== "" || clearing.visible)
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
                onTyped: {
                    if (panel.prepared)
                        return;
                    panel.prepared = true;
                    assistant.prepare();
                }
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
        }

        Thread {
            objectName: "thread"
            // The straight part of the edge, between round corners.
            anchors.left: parent.left
            anchors.leftMargin: theme.radius
            anchors.right: parent.right
            anchors.rightMargin: theme.radius
            running: panel.visible && (panel.working || panel.state === "transcribing")
            remaining: panel.asking ? question.remaining : -1
        }
    }
}
