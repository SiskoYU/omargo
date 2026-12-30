import QtQuick
import QtQuick.Layouts
import org.kde.layershell 1.0 as LayerShell
import "Marks.js" as Marks

// The panel under the bar: where a request comes in, what Omargo is doing with
// it, and the answer. It decides nothing itself: the assistant's state picks
// what is shown, and every click goes back to the assistant.
//
// It is one window with two faces: a small box over the windows (PanelBox), or a
// strip over the full width that has a place of its own (PanelStrip). So there is
// one draft, one owner of the keyboard, and never both.
Window {
    id: panel

    signal settingsWanted()
    signal sidebarWanted()

    // The strip rather than the box. It turns only while the window is hidden: the
    // compositor takes the name and the place of a surface from when it is made.
    property bool docked: false
    readonly property Item face: docked && strip.item ? strip.item : box
    // For the faces, where "panel" is their own word for it.
    readonly property var self: panel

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
    // What is asked now came out of the field here.
    property bool sending: false
    property string stateBefore
    // The first letter typed after opening gets the assistant started.
    property bool prepared: false
    // Drawn once without showing it: see warmUp().
    property bool warming: false
    // The monitor to be on, and the one it was put on. The window's own screen
    // can't tell: after hiding, it goes back to the first one by itself.
    property var monitor: choose(Application.screens)
    property string shownOn
    // At the bottom of the monitor, because something to point at is where the
    // panel would be. It stays there until the panel closes.
    property bool low: false
    // The last request, for the Up key; startOver() forgets it.
    property string previous

    // While Omargo works on the desktop the panel keeps out of the way.
    readonly property bool slim: (working && !answering || state === "paused") && !adding
    readonly property bool hearing: state === "hearing"
    // One size for every state: a surface that changed size on every frame of
    // an animation would stutter. What isn't drawn on lets clicks through.
    // The strip is as wide as the monitor, so that one is only as high as it is
    // drawn, and changes at once. What goes by the height goes by this: a window that
    // is hidden doesn't tell that it got another one.
    readonly property int tall: docked ? face.implicitHeight : monitor ? Math.min(monitor.height - 80, Math.round(monitor.height * 0.4) + 320) : 640
    readonly property int boxWidth: hearing ? Math.min(320, width) : slim ? Math.min(460, width) : width
    readonly property int boxHeight: box.wanted
    // Where the box is going, not where it is on its way there.
    readonly property rect boxTarget: docked ? Qt.rect(0, 0, width, tall) : Qt.rect(Math.round((width - boxWidth) / 2), low ? tall - boxHeight : 0, boxWidth, boxHeight)
    readonly property rect hanging: docked ? face.hanging : Qt.rect(0, 0, 0, 0)
    readonly property int margin: docked ? 0 : 10
    // How far down its monitor the strip comes, with what hangs under it. The small
    // panel gives way itself, see dodge().
    readonly property int taken: docked && visible && !warming && monitor ? panelWindow.position.y + boxTarget.y + boxTarget.height - monitor.virtualY : 0

    readonly property string notice: state === "problem" ? assistant.problem.message || qsTr("Something went wrong.")
                                   : state === "ready" && lacksAi ? qsTr("Omargo has no AI to work with yet") : ""
    readonly property string noticeAction: {
        const action = state === "problem" ? assistant.problem.action || "" : lacksAi ? "choose" : "";
        return { "choose": qsTr("Choose an AI"), "settings": qsTr("Open settings"), "retry": qsTr("Try again"), "afresh": qsTr("Start afresh"),
                 "goon": qsTr("Go on"), "repair": qsTr("Repair it") }[action] || "";
    }

    // The parts of the whole task, when the AI said what those are, and the one it is
    // at. That one stays there while the AI thinks: steps come and go.
    readonly property var plan: settings.showsNext && (working && !answering || state === "paused") ? assistant.plan : []
    readonly property string part: plan[assistant.planPart] || ""
    // The step in hand, or that it is looking at what came of the last one.
    readonly property string step: !working ? ""
        : (state === "acting" || assistant.stepCount === 0) && assistant.step !== "" ? assistant.step
        : answering ? qsTr("Answering…")
        : assistant.stepCount === 0 ? (assistant.slow ? qsTr("Still thinking…") : qsTr("Thinking…"))
        : assistant.slow ? qsTr("Still looking at the screen…") : qsTr("Looking at the screen…")
    // What it is doing, for whichever face shows it.
    readonly property string doing: state === "paused" ? (assistant.waitsFor || (assistant.toldToWait ? qsTr("Waiting for you") : qsTr("You used the mouse or keyboard")))
        : part || step
    // And what comes of what the microphone hears.
    readonly property string hears: voice.obstacle === "taken" ? qsTr("Another app uses the microphone")
        : voice.obstacle === "muted" ? qsTr("I hear nothing. Is your microphone on?")
        : voice.obstacle === "gone" ? qsTr("No microphone. Is it connected?")
        : assistant.nameFirst ? qsTr("Say “Omargo” first") : qsTr("Listening. Just say it.")

    objectName: "panel"
    title: "Omargo"
    flags: Qt.FramelessWindowHint
    color: "transparent"
    width: docked && monitor ? monitor.width : Math.min(560, monitor ? monitor.width - 16 : 560)
    height: tall
    visible: false

    readonly property string scope: docked ? "omargo-bar" : "omargo-panel"
    LayerShell.Window.scope: scope
    LayerShell.Window.layer: LayerShell.Window.LayerOverlay
    LayerShell.Window.anchors: panel.docked ? LayerShell.Window.AnchorTop | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
                               : panel.low ? LayerShell.Window.AnchorBottom : LayerShell.Window.AnchorTop
    LayerShell.Window.margins.top: panel.margin
    LayerShell.Window.margins.bottom: panel.margin
    // What hangs under the strip lies over the windows: the place it has stays the
    // same, so nothing moves.
    LayerShell.Window.exclusionZone: panel.docked ? Look.strip : 0
    LayerShell.Window.keyboardInteractivity: assistant.wantsKeyboard ? LayerShell.Window.KeyboardInteractivityExclusive
                                                                     : LayerShell.Window.KeyboardInteractivityNone

    // A layer surface keeps the monitor it was made on, so moving to another
    // one takes hiding it first.
    function settle() {
        if (warming)
            visible = warming = false;
        monitor = choose(Application.screens);
        const wanted = assistant.shown && monitor !== null;
        const turning = visible && docked !== assistant.docked;
        if (visible && (!wanted || turning || monitor.name !== shownOn)) {
            visible = false;
            turned = turning;
            if (wanted)
                comesBack.restart();
        }
        if (!visible)
            turn();
        if (!wanted)
            low = turned = false;
        if (!wanted || visible || comesBack.running)
            return;
        place();
        // What was being written goes on in the other face.
        if (!turned) {
            prepared = false;
            adding = working && assistant.wantsKeyboard;
        }
        turned = false;
        visible = true;
        panelWindow.locate(panel, scope, margin, low);
        focusRight();
    }

    // Hyprland doesn't always give the keyboard to a surface that comes in the same
    // moment as the one before it went.
    property bool turned: false
    readonly property Timer comesBack: Timer { interval: 40; onTriggered: panel.settle() }

    // Where it belongs, or else where it was. With the last monitor gone Qt makes
    // one up without a size, and a surface as wide as that ends the connection to
    // the compositor, and Omargo with it. So none will do as well.
    function choose(screens: var): var {
        const there = screens.filter(screen => screen.width > 0 && screen.height > 0);
        const named = name => there.find(screen => screen.name === name);
        return named(assistant.screen) || named(shownOn) || there[0] || null;
    }

    function turn() {
        if (docked === assistant.docked)
            return;
        const written = face.text, caret = face.caret;
        face.text = "";
        docked = assistant.docked;
        low = false;
        face.text = written;
        face.caret = caret;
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
        if (!visible || warming || docked || !monitor || !covers(low) || covers(!low))
            return;
        visible = false;
        low = !low;
        if (assistant.wantsKeyboard)
            comesBack.restart();
        settle();
    }

    // The first time costs a graphics context, shaders and letters, and takes
    // some 200 ms. Have that behind us before the user asks for the panel.
    function warmUp() {
        if (visible || assistant.shown || !monitor)
            return;
        place();
        // As the small one, whatever it will be: that takes no place from the windows.
        // The strip is drawn in it as well.
        docked = false;
        warming = true;
        visible = true;
    }

    function focusRight() {
        if (!assistant.wantsKeyboard)
            return;
        if (state === "paused")
            face.focusResume();
        else if (asking)
            face.focusNo();
        else if (open || adding)
            face.focusField();
    }

    function shape() {
        const where = docked ? face.line : boxTarget;
        panelWindow.setInput(panel, where, assistant.clickThrough || warming, hanging);
        const there = visible && !warming && (panelWindow.found || !docked), corner = panelWindow.position;
        const placed = part => there ? Qt.rect(corner.x + part.x, corner.y + part.y, part.width, part.height) : Qt.rect(0, 0, 0, 0);
        // Not as one: beside what hangs under the strip a click is for the window there.
        assistant.setPanelBox(placed(where), placed(hanging));
    }

    function typed() {
        if (prepared)
            return;
        prepared = true;
        assistant.prepare();
    }

    function send(text: string) {
        if (text === "") {
            // Enter on nothing takes what is offered.
            if (noticeAction !== "")
                help();
            return;
        }
        // What is written waits in the strip until there is an AI for it.
        if (docked && lacksAi) {
            help();
            return;
        }
        adding = false;
        face.text = "";
        sending = true;
        assistant.ask(text);
        sending = false;
    }

    function help() {
        const action = state === "problem" ? assistant.problem.action : "settings";
        if (["retry", "afresh", "goon"].includes(action))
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
        face.text = "";
        previous = "";
        assistant.startOver();
    }

    onBoxTargetChanged: shape()
    onHangingChanged: shape()
    onVisibleChanged: shape()
    onFrameSwapped: if (warming) Qt.callLater(settle)
    onStateChanged: {
        const atTheField = ["ready", "done", "problem"].includes(stateBefore);
        stateBefore = state;
        // "working" can still be about the state before this one.
        if (!["thinking", "acting", "paused"].includes(state))
            adding = false;
        // A request that comes from elsewhere doesn't hide what is being written, nor the
        // field that somebody is about to write in: it can be talk in the room.
        else if (assistant.wantsKeyboard && !sending && (atTheField || docked && face.text !== ""))
            adding = true;
        Qt.callLater(focusRight);
    }
    Component.onCompleted: settle()

    Connections {
        target: assistant
        function onStateChanged() { panel.settle(); }
        function onShownChanged() { panel.settle(); }
        function onDockedChanged() { panel.settle(); }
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
            // During a task the keyboard is only here to add something, also when it
            // was the shortcut or the icon in the bar that asked for it.
            if (panel.working)
                panel.adding = assistant.wantsKeyboard;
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
        value: panel.face.text !== ""
    }
    Connections {
        target: panelWindow
        function onPositionChanged() { panel.shape(); }
        function onOpened() { assistant.hide(); }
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

    PanelBox {
        id: box
        objectName: "box"
        panel: self
        visible: !panel.docked
    }

    // Made ahead for who has the strip, so that it is there at once.
    Loader {
        id: strip
        active: panel.docked || settings.presentation === "bar"
        visible: panel.docked || panel.warming
        sourceComponent: PanelStrip {
            objectName: "strip"
            panel: self
            width: panel.docked ? panel.width : panel.monitor ? panel.monitor.width : 0
            opacity: panel.warming ? 0.0015 : 1
        }
    }
}
