import QtQuick
import QtQuick.Layouts

// The panel as a strip under the desktop's bar, from one side of the monitor to
// the other. The windows make room for one line of it, once; what needs more than
// that hangs under it, over the windows, and moves nothing.
Item {
    id: strip

    required property var panel
    property alias text: entry.text
    property alias caret: entry.caret
    // What of it takes clicks: the line, and what hangs under that.
    readonly property rect line: Qt.rect(0, 0, width, Look.strip)
    readonly property rect hanging: hang.visible ? Qt.rect(hang.x, hang.y, hang.width, hang.height) : Qt.rect(0, 0, 0, 0)

    readonly property bool paused: panel.state === "paused"
    readonly property bool talking: panel.state === "listening" || panel.state === "transcribing"
    readonly property bool typing: panel.open || panel.adding
    readonly property bool reversed: Application.layoutDirection === Qt.RightToLeft
    // The microphone is open. It can hear everything and go by little of it.
    readonly property bool open: assistant.listening || panel.state === "listening"
    readonly property bool aloof: voice.obstacle !== "" || assistant.nameFirst

    // The sizes of the line. On a wide monitor there is room for more air.
    readonly property int edge: width >= 1600 ? 20 : width >= 1000 ? 16 : 8
    readonly property int big: width >= 1600 ? 16 : width >= 1000 ? 15 : 14
    readonly property int markSize: 32
    readonly property int dividerHeight: 34
    readonly property int widestHang: 880

    // How much it leaves out, from 0 for nothing to 7: the first at which all the
    // rest fits. In this order go the request, the second step to come, every step
    // to come, the model, the words of labels and buttons, and most of the wave.
    readonly property int tight: {
        for (let step = 0; step < 7; ++step)
            if (need(step) <= width)
                return step;
        return 7;
    }

    readonly property string model: {
        const ai = providers.current;
        const chosen = (ai.models || []).find(one => one.id === ai.model);
        return !settings.showsModel ? "" : chosen && chosen.name || ai.model || ai.name || "";
    }
    // Why Omargo itself waits is to be read to the end: it hangs where it doesn't fit.
    readonly property bool explains: paused && assistant.waitsFor !== "" && tight >= 5
    readonly property string request: settings.showsRequest && (panel.working || paused) ? assistant.request : ""
    // The parts of the whole task, when the AI said what those are. Otherwise only the
    // steps that are certain are there to show.
    readonly property bool planned: panel.part !== "" && !panel.adding
    readonly property var upcoming: panel.adding || !settings.showsNext ? [] : planned ? panel.plan.slice(assistant.planPart + (paused ? 0 : 1))
        : panel.state === "acting" ? assistant.upcomingActions : []
    readonly property var behind: planned ? panel.plan.slice(0, assistant.planPart) : []
    // What of the plan the wide line has room for on top of the part in hand and the two
    // after it: first the rest of what comes, then what is done, the newest first.
    readonly property var extra: {
        const found = { later: 0, before: 0 };
        if (!planned || tight >= 2)
            return found;
        const room = words => 12 + partWidth(words);
        // There is room for how many more there are in it, which the last one doesn't need.
        let left = width - need(tight);
        for (let i = 2; i < upcoming.length && left + (i === upcoming.length - 1 ? countWidth : 0) >= room(upcoming[i]); ++i) {
            left -= room(upcoming[i]);
            ++found.later;
        }
        left -= 2 * gapAt(tight) + 1;
        for (let i = behind.length - 1; i >= 0 && left >= room(behind[i]); --i) {
            left -= room(behind[i]);
            ++found.before;
        }
        return found;
    }
    // How what is said gets to be a request. Until its name is said the AI gets
    // nothing of it.
    readonly property bool aiHears: settings.hearing === "ai" && (providers.current.hears || providers.hearsNow) && !assistant.nameFirst
    readonly property bool voiceLeaves: aiHears && providers.current.leavesPc === true
    readonly property string listener: voiceLeaves ? providers.current.name : aiHears ? qsTr("on this PC, with %1").arg(providers.current.name)
        : voice.available && voice.canWrite() ? qsTr("on this PC") : ""
    readonly property string listenerLabel: voiceLeaves ? qsTr("Your voice goes to") : qsTr("Your voice stays")

    // One thing to tell, next to the field when it is short.
    readonly property bool answered: visible && (panel.state === "done" || panel.answering)
    readonly property string answer: !answered ? "" : assistant.answer !== "" ? assistant.answer : qsTr("Done.")
    readonly property string told: panel.notice === "" ? answer
        : panel.state === "problem" ? panel.notice : qsTr("Pick one that runs on this PC, a subscription you have, or your own key.")
    readonly property string toldLabel: panel.notice === "" ? qsTr("Omargo says") : panel.state === "problem" ? qsTr("That didn't work") : panel.notice
    // One line, and nothing in it that Markdown makes something else of.
    readonly property bool plain: told !== "" && !panel.answering && told.length < 200 && !/[\n\r\v\f\u0085\u2028\u2029]/.test(told)
        && (panel.notice !== "" || !/[*_`#\[\]<>|~\\]|&\w+;|https?:|www\.|^\s*([-+]|\d+[.)])\s/.test(told))
    readonly property bool briefly: plain && need(4, true) <= width
    // The whole question fits on the line, whatever else has to go for it.
    readonly property bool flat: panel.asking && question.fitsOneLine && need(7, true) <= width

    readonly property bool choresInLine: chores.wanted && tight < 3

    readonly property color gold: Look.readable(theme.colors.yellow || theme.accent, Look.raised)

    implicitHeight: hang.visible ? hang.y + hang.height : Look.strip

    LayoutMirroring.enabled: reversed
    LayoutMirroring.childrenInherit: true

    function focusField() {
        entry.focusField();
    }
    function focusResume() {
        resume.forceActiveFocus(Qt.TabFocusReason);
    }
    function focusNo() {
        question.focusNo();
    }

    function gapAt(step: int): int {
        return step >= 5 ? 8 : width >= 1600 ? 24 : width >= 1000 ? 16 : 10;
    }
    function barsAt(step: int): int {
        // With a field to type in as well as a button to go on, the narrowest has no room for any.
        return step < 6 ? 24 : step < 7 ? 10 : panel.adding && paused ? 0 : 5;
    }
    function words(step: int, label: real, said: real): real {
        // Without a label over it there is room for more than one line.
        return Math.ceil(step < 5 ? Math.max(label, said) : step === 5 ? said : Math.max(said * 0.6 + 20, Math.min(said, 110))) + 1;
    }
    function button(step: int, one: Item): real {
        return !one.wanted ? 0 : (step < 5 ? one.spelledOut : one.implicitHeight) + 8;
    }

    // How wide all of it is with that much left out, and with the whole question or
    // what there is to tell on the line. It goes by the size of the words, and not by
    // where they are: that would go round in circles.
    function need(step: int, whole = flat || briefly): real {
        const gap = gapAt(step);
        let sum = 2 * edge + markSize;
        if (step < 5)
            sum += 10 + Math.max(nameSize.advanceWidth, step < 4 ? Math.min(180, modelSize.advanceWidth) : 0);
        if (sound.visible)
            sum += gap + talk.implicitWidth + (wave.wanted && barsAt(step) > 0 ? 6 + barsAt(step) * 5 - 2 : 0);
        if (step < 6)
            sum += gap + 1;
        if (debugLog.on)
            sum += gap + 18 + (step < 2 ? 12 + Math.min(260, Math.max(loggedSize.advanceWidth, markedSize.advanceWidth)) : 0) + (step < 1 && panel.open ? 24 + notRightSize.advanceWidth + 56 + readSize.advanceWidth : 0);
        if (panel.asking)
            return sum + gap + (whole ? question.flatWidth : words(step, asksSize.advanceWidth, belowSize.advanceWidth));

        if (request !== "" && step < 1)
            sum += 2 * gap + 1 + requestWidth;
        if (panel.working || paused) {
            if (!panel.adding || step < 4)
                sum += gap + nowWidth(step);
            if (upcoming.length > 0 && step < 3)
                sum += 2 * gap + 1 + words(step, nextSize.advanceWidth, firstSize.advanceWidth + (upcoming.length > 1 && step < 2 ? 40 + secondSize.advanceWidth : 0))
                    + (planned && upcoming.length > (step < 2 ? 2 : 1) ? countWidth : 0);
        }
        if (panel.hearing || talking) {
            sum += gap + words(step, microphoneSize.advanceWidth, hearsSize.advanceWidth);
            if (listener !== "" && step < 3)
                sum += 2 * gap + 1 + words(step, understoodSize.advanceWidth, listenerSize.advanceWidth);
        }
        if (typing) {
            sum += gap + (step >= 5 ? Math.max(110, Math.ceil(invitationInShort.advanceWidth) + 32) : panel.adding ? 200 : 240);
            if (whole)
                sum += gap + words(0, toldLabelSize.advanceWidth, toldSize.advanceWidth) + 12 + (panel.notice === "" ? 32 : panel.noticeAction !== "" ? helping.spelledOut : 0);
            if (chores.wanted && step < 3)
                sum += gap + chores.length;
            if (panel.open && !lacksAi && step < 2)
                sum += gap + words(step, aiLabelSize.advanceWidth, Math.min(300, aiSize.advanceWidth));
            if (panel.open && step < 1)
                sum += gap + hint.room;
        }
        // What keeps the buttons on the right has a gap of its own.
        return sum + (typing ? 1 : 2) * gap - 8 + button(step, more) + button(step, resume) + button(step, deaf) + button(step, run)
            + (stop.wanted ? stop.spelledOut + 8 : 0) + (pen.wanted ? 40 : 0) + (panel.adding && step >= 5 ? 0 : settings.sidebar ? 80 : 40) + (close.wanted ? 40 : 0);
    }
    readonly property bool lacksAi: panel.lacksAi
    readonly property real requestWidth: Math.min(Math.max(words(0, requestLabelSize.advanceWidth, requestSize.advanceWidth), 200), width * 0.22)
    // A part of the plan with its sign, and "+2" for those there is no room for.
    readonly property int countWidth: 48
    function partWidth(words: string): int {
        return 26 + Math.ceil(letters.advanceWidth(words));
    }
    function nowWidth(step: int): real {
        // A column of its own while there is room, so that what comes next stays put. The
        // small words over a part of the plan change with every step, and get what is left.
        return Math.max(words(step, nowLabelSize.advanceWidth, doingSize.advanceWidth) + (step < 7 ? 24 : 0),
                        planned && !paused ? [400, 300, 240, 200, 200][step] || 0 : upcoming.length > 0 && step < 2 ? 220 : 0);
    }

    component Size: TextMetrics {
        property int pixels: strip.big
        font.pixelSize: pixels
        font.weight: Font.Medium
    }
    component LabelSize: Size { pixels: Look.small }
    Size { id: nameSize; text: "Omargo"; font.weight: Font.DemiBold }
    LabelSize { id: modelSize; text: strip.model }
    LabelSize { id: requestLabelSize; text: qsTr("Request") }
    Size { id: requestSize; text: strip.request }
    LabelSize { id: nowLabelSize; text: now.said }
    FontMetrics {
        id: letters
        font.pixelSize: strip.big
        font.weight: Font.Medium
    }
    Size { id: doingSize; text: strip.panel.doing; font.weight: Font.DemiBold }
    LabelSize { id: nextSize; text: qsTr("Next") }
    Size { id: firstSize; text: strip.upcoming[0] || "" }
    Size { id: secondSize; text: strip.upcoming[1] || "" }
    LabelSize { id: microphoneSize; text: qsTr("Microphone") }
    Size { id: hearsSize; text: heard.words; font.weight: Font.DemiBold }
    LabelSize { id: understoodSize; text: strip.listenerLabel }
    Size { id: listenerSize; text: strip.listener }
    LabelSize { id: toldLabelSize; text: strip.toldLabel }
    Size { id: toldSize; text: strip.plain ? strip.told : "" }
    Size { id: invitationInShort; pixels: Look.entry; text: strip.panel.adding ? qsTr("Add this") : qsTr("Ask me") }
    Size { id: invitation; pixels: Look.entry; text: strip.panel.adding ? qsTr("Add something to this") : qsTr("Ask, or tell me what to do") }
    LabelSize { id: aiLabelSize; text: ai.label }
    Size { id: aiSize; text: ai.words }
    LabelSize { id: keysSize; text: qsTr("Enter to send, Shift+Enter for a new line") }
    LabelSize { id: asksSize; text: qsTr("Omargo asks first") }
    Size { id: belowSize; text: below.words }
    LabelSize { id: loggedSize; text: debugLog.problem !== "" ? debugLog.problem : qsTr("Keeping a log on this PC") }
    LabelSize { id: markedSize; text: qsTr("Marked in the debug log") }
    LabelSize { id: notRightSize; text: qsTr("Something went wrong") }
    LabelSize { id: readSize; text: qsTr("Open the log") }

    // A label with the words it is about under it. In a narrow place only the
    // words are left, and then they may take more than one line.
    component Part: ColumnLayout {
        id: part
        property string name
        property string label
        property string words
        property string sign
        property bool hollow: false
        property color ink: Look.text
        property color labelInk: Look.quiet
        property color signInk: ink
        property int weight: Font.Medium
        // How wide it has to be, and all it has a use for.
        property real room: 0
        property real most: room

        Layout.fillWidth: true
        Layout.minimumWidth: 40
        Layout.preferredWidth: room
        Layout.maximumWidth: most
        spacing: 1

        Words {
            Layout.fillWidth: true
            objectName: part.name === "" ? "" : part.name + "Label"
            visible: strip.tight < 5 && text !== ""
            text: part.label
            maximumLineCount: 1
            color: part.labelInk
            font.pixelSize: Look.small
            font.weight: Font.Medium
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Icon {
                visible: part.sign !== "" && strip.tight < 7
                name: part.sign
                hollow: part.hollow
                color: part.signInk
                rotation: name === "next" && strip.reversed ? 180 : 0
            }
            Words {
                Layout.fillWidth: true
                objectName: part.name
                text: part.words
                maximumLineCount: strip.tight < 5 ? 1 : strip.tight < 7 ? 2 : 3
                color: part.ink
                font.pixelSize: strip.tight < 6 ? strip.big : strip.tight < 7 ? 14 : Look.small
                font.weight: part.weight
            }
        }
    }
    component Divider: Rectangle {
        implicitWidth: 1
        implicitHeight: strip.dividerHeight
        color: Look.line
    }

    Rectangle {
        width: parent.width
        height: Look.strip
        color: Look.surface
    }

    // Under the line, where the middle of it begins, and only as big as it has to
    // be: what is beside it stays to be seen and clicked on. Its words begin right
    // under the field, or where that will be.
    Rectangle {
        id: hang
        objectName: "hang"

        // As far as the field comes out from under the line.
        readonly property int beyond: strip.typing && frame.height > field.height ? Math.ceil(field.y + frame.height) + 10 - y : 0
        readonly property int beside: strip.width - (strip.reversed ? strip.width - end : start)
        readonly property int column: Math.min(strip.widestHang, beside < 560 ? strip.width : beside)
        // The last thing before the middle, whatever is there now.
        readonly property Item before: strip.tight < 6 ? divider : sound.visible ? sound : self
        readonly property int start: row.x + (strip.typing ? field.x : before.x + before.width + row.spacing) - 16
        readonly property int end: row.x + (strip.typing ? field.x + field.width : before.x - row.spacing) + 16
        readonly property int most: (strip.panel.monitor ? strip.panel.monitor.height : 1000) - Look.strip - 100

        // Asked of what there is to show: a layout that isn't on the screen itself doesn't
        // notice that one of its parts would like to be.
        readonly property bool filled: strip.panel.asking && !strip.flat || strip.explains || choresPlace.wanted
            || !strip.briefly && (strip.panel.notice !== "" || strip.answered)

        visible: strip.visible && !strip.panel.warming && (beyond > 0 || filled)
        width: beyond > 0 ? Math.min(strip.width, content.implicitHeight > 0 ? Math.max(column, end - start) : end - start) : column
        height: Math.min(most, beyond + (content.implicitHeight > 0 ? content.implicitHeight + 28 : 0) + 1)
        x: Math.max(0, Math.min(strip.width - width, strip.reversed ? end - width : start))
        y: Look.strip - 1
        color: Look.surface
        border.width: 1
        border.color: Look.edge

        ColumnLayout {
            id: content
            x: strip.reversed ? parent.width - width - 16 : 16
            y: hang.beyond + 14
            width: hang.column - 32
            height: Math.min(implicitHeight, hang.height - y - 14)
            spacing: 12

            Item {
                id: questionPlace
                Layout.fillWidth: true
                implicitHeight: question.implicitHeight
                visible: strip.panel.asking && !strip.flat
            }
            PanelNotice {
                objectName: "notice"
                Layout.fillWidth: true
                visible: strip.panel.notice !== "" && !strip.briefly
                sign: strip.panel.state === "problem" ? "warning" : "chip"
                title: strip.panel.notice
                detail: strip.panel.state === "problem" ? "" : strip.told
                action: strip.panel.noticeAction
                onChosen: strip.panel.help()
            }
            PanelNotice {
                objectName: "reason"
                Layout.fillWidth: true
                visible: strip.explains
                sign: "pause"
                title: assistant.waitsFor
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                visible: strip.answered && !strip.briefly && strip.panel.notice === ""
                spacing: 4
                PanelAnswer {
                    id: answerView
                    objectName: "answerView"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    answer: strip.answer
                    tallest: Math.round((strip.panel.monitor ? strip.panel.monitor.height : 1000) * 0.4)
                    onTyped: text => entry.add(text)
                    onOpened: assistant.hide()
                }
                IconButton {
                    id: copy
                    objectName: "copy"
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: -6
                    // Its place is there from the first word, or the lines would break anew.
                    enabled: strip.panel.state === "done"
                    opacity: enabled ? 1 : 0
                    sign: "copy"
                    text: qsTr("Copy the answer")
                    onClicked: answerView.copy()
                }
            }
            // Where a link goes, before it is clicked.
            Words {
                objectName: "link"
                Layout.fillWidth: true
                visible: answerView.visible && /\]\(|https?:|www\./.test(strip.answer)
                text: answerView.pointedAt
                maximumLineCount: 1
                elide: Text.ElideMiddle
                color: Look.quiet
                font.pixelSize: Look.small
            }
            Item {
                id: choresPlace
                readonly property bool wanted: chores.wanted && !strip.choresInLine
                Layout.fillWidth: true
                implicitHeight: chores.implicitHeight
                visible: wanted
            }
        }
    }

    // On top of what hangs, which begins under it.
    Rectangle {
        y: Look.strip - 1
        width: parent.width
        height: 1
        color: theme.accent
    }

    RowLayout {
        id: row
        objectName: "stripRow"
        x: strip.edge
        width: strip.width - 2 * strip.edge
        height: Look.strip - 1
        spacing: strip.gapAt(strip.tight)

        RowLayout {
            id: self
            spacing: 10
            Layout.fillWidth: false
            Layout.minimumWidth: implicitWidth
            Image {
                source: "qrc:/omargo.svg"
                sourceSize: Qt.size(2 * strip.markSize, 2 * strip.markSize)
                Layout.preferredWidth: strip.markSize
                Layout.preferredHeight: strip.markSize
                Accessible.ignored: true
            }
            ColumnLayout {
                visible: strip.tight < 5
                spacing: 0
                Words {
                    text: "Omargo"
                    font.pixelSize: strip.big
                    font.weight: Font.DemiBold
                }
                Words {
                    objectName: "model"
                    Layout.maximumWidth: 180
                    visible: strip.tight < 4 && text !== ""
                    text: strip.model
                    wrapMode: Text.NoWrap
                    color: Look.quiet
                    font.pixelSize: Look.small
                }
            }
        }

        RowLayout {
            id: sound
            visible: voice.available || strip.open
            spacing: 6

            TalkButton {
                id: talk
                objectName: "talk"
                enabled: strip.panel.open || strip.talking || strip.panel.hearing
                // Also when there is nothing to press, it says whether it hears.
                opacity: 1
                hearing: strip.panel.state === "listening"
                staysOn: settings.talking === "always" || strip.panel.hearing
                sign: strip.open && voice.obstacle !== "" ? "muted" : "microphone"
                ink: strip.open && !strip.aloof ? Look.accentText : hovered || visualFocus ? Look.text : Look.quiet
                onTalked: assistant.startListening()
                onFinished: assistant.finishListening()
                onKept: assistant.listen(!assistant.listening)
            }
            // It keeps its place through silence, or all the rest would jump at every word.
            VoiceWave {
                id: wave
                objectName: "wave"
                readonly property bool wanted: settings.showsLevels && strip.open
                visible: wanted && bars > 0
                bars: strip.barsAt(strip.tight)
                live: visible && strip.panel.visible && (strip.panel.state === "listening" || (voice.speaking && !strip.aloof))
            }
        }

        Divider {
            id: divider
            visible: strip.tight < 6
        }

        Item {
            id: questionLine
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: strip.flat
        }
        // While the question itself hangs under the line.
        Part {
            id: below
            room: strip.words(strip.tight, asksSize.advanceWidth, belowSize.advanceWidth)
            most: strip.width
            visible: strip.panel.asking && !strip.flat
            name: "below"
            label: qsTr("Omargo asks first")
            labelInk: strip.gold
            words: qsTr("Read the question below")
            weight: Font.DemiBold
        }

        Part {
            room: strip.requestWidth
            visible: strip.request !== "" && strip.tight < 1
            name: "request"
            label: qsTr("Request")
            words: strip.request
        }
        Divider { visible: strip.request !== "" && strip.tight < 1 }
        Repeater {
            model: strip.extra.before
            Part {
                required property int index
                Layout.leftMargin: index > 0 ? 12 - row.spacing : 0
                room: strip.partWidth(words)
                name: "done-" + index
                readonly property int at: strip.behind.length - strip.extra.before + index
                // A check mark is only for what went as it should.
                readonly property bool done: assistant.planDone[at] === true
                // Level with the first one, which has the label for all of them.
                label: index > 0 ? " " : strip.behind.every((one, i) => i < at || assistant.planDone[i] === true) ? qsTr("Done") : qsTr("Before this")
                words: strip.behind[at] || ""
                sign: done ? "check" : ""
                ink: Look.quiet
                signInk: Look.good
            }
        }
        Divider { visible: strip.extra.before > 0 }
        Part {
            id: now
            room: strip.nowWidth(strip.tight)
            most: strip.tight < 5 ? room : strip.nowWidth(5)
            visible: (strip.panel.working || strip.paused) && (!strip.panel.adding || strip.tight < 4)
            readonly property string callsFor: strip.paused && assistant.missesName ? qsTr("Say “Omargo, go on” to continue") : ""
            name: "line"
            // What always has to be there to read, and all of it.
            readonly property string said: callsFor !== "" ? callsFor : strip.paused ? qsTr("Paused")
                : assistant.heardMore ? qsTr("I heard you, and take it along")
                : strip.planned ? qsTr("Now, %1 of %2").arg(assistant.planPart + 1).arg(strip.panel.plan.length)
                : assistant.slow && strip.panel.state === "acting" ? qsTr("Still working on it…") : qsTr("Now")
            label: strip.planned && !strip.paused && !assistant.heardMore ? qsTr("%1 · %2").arg(said).arg(assistant.slow && strip.panel.state === "acting" ? qsTr("Still working on it…") : strip.panel.step) : said
            // Without a label there is no more room for why than its button already tells.
            words: strip.explains ? qsTr("See below why") : strip.paused && strip.tight >= 6 ? qsTr("Paused") : strip.panel.doing
            sign: strip.paused ? "pause" : "pointer"
            hollow: assistant.pointerVisible
            ink: strip.paused ? strip.gold : Look.accentText
            weight: Font.DemiBold
        }
        Divider { visible: next.visible }
        Part {
            id: next
            room: strip.words(strip.tight, nextSize.advanceWidth, firstSize.advanceWidth)
            visible: strip.upcoming.length > 0 && strip.tight < 3
            name: "next"
            label: qsTr("Next")
            words: strip.upcoming[0] || ""
        }
        Part {
            Layout.leftMargin: 12 - row.spacing
            room: 25 + Math.ceil(secondSize.advanceWidth)
            visible: next.visible && strip.upcoming.length > 1 && strip.tight < 2
            name: "afterNext"
            // Level with the one before it.
            label: " "
            words: strip.upcoming[1] || ""
            sign: "next"
            signInk: Look.quiet
        }
        Repeater {
            model: next.visible ? strip.extra.later : 0
            Part {
                required property int index
                Layout.leftMargin: 12 - row.spacing
                room: strip.partWidth(words)
                name: "later-" + index
                label: " "
                words: strip.upcoming[2 + index] || ""
                sign: "next"
                signInk: Look.quiet
            }
        }
        // As many again as there is no room for.
        Part {
            readonly property int others: strip.upcoming.length - (strip.tight < 2 ? 2 : 1) - strip.extra.later
            Layout.leftMargin: 12 - row.spacing
            room: 36
            visible: next.visible && strip.planned && others > 0
            name: "more-to-come"
            label: " "
            words: qsTr("+%1").arg(others)
            ink: Look.quiet
        }

        Part {
            id: heard
            room: strip.words(strip.tight, microphoneSize.advanceWidth, hearsSize.advanceWidth)
            most: strip.tight < 5 ? room : strip.words(5, 0, hearsSize.advanceWidth)
            visible: strip.panel.hearing || strip.talking
            name: "hearing"
            label: qsTr("Microphone")
            words: strip.panel.state === "transcribing" ? qsTr("Writing down what you said…")
                : strip.panel.state === "listening" ? (talk.latched ? qsTr("Listening… click again to send") : qsTr("Listening… let go to send"))
                : strip.panel.hears
            ink: !strip.talking && voice.obstacle !== "" ? strip.gold : !strip.talking && assistant.nameFirst ? Look.text : Look.accentText
            weight: Font.DemiBold
        }
        Divider { visible: understood.visible }
        Part {
            id: understood
            room: strip.words(strip.tight, understoodSize.advanceWidth, listenerSize.advanceWidth)
            visible: heard.visible && strip.listener !== "" && strip.tight < 3
            name: "listener"
            label: strip.listenerLabel
            words: strip.listener
        }

        // What there is to tell, when that is short.
        Part {
            room: strip.words(0, toldLabelSize.advanceWidth, toldSize.advanceWidth)
            visible: strip.briefly
            name: "told"
            label: strip.toldLabel
            labelInk: strip.panel.notice !== "" ? strip.gold : Look.quiet
            words: strip.plain ? strip.told : ""
        }
        IconButton {
            objectName: "copyTold"
            Layout.leftMargin: 12 - row.spacing
            visible: strip.briefly && strip.panel.notice === ""
            sign: "copy"
            text: qsTr("Copy the answer")
            onClicked: answerView.copy()
        }
        PushButton {
            id: helping
            objectName: "helping"
            Layout.leftMargin: 12 - row.spacing
            visible: strip.briefly && text !== ""
            look: "main"
            text: strip.panel.noticeAction
            onClicked: strip.panel.help()
        }

        // Several lines of typing come out from under the line; the field stays put.
        Item {
            id: field
            Layout.fillWidth: true
            Layout.minimumWidth: 60
            implicitHeight: 38
            visible: strip.typing

            Rectangle {
                id: frame
                objectName: "frame"
                width: parent.width
                height: Math.max(field.height, entry.implicitHeight + 6)
                radius: Look.smallRadius
                color: Look.raised
                border.width: 1
                border.color: assistant.wantsKeyboard ? theme.accent : Look.edge

                PanelEntry {
                    id: entry
                    objectName: "entry"
                    anchors.fill: parent
                    anchors.margins: 3
                    anchors.topMargin: 4
                    anchors.leftMargin: 11
                    sign: strip.tight >= 5 ? "" : strip.panel.adding ? "plus" : "pen"
                    placeholder: frame.width - 60 < invitation.advanceWidth ? invitationInShort.text : invitation.text
                    previous: strip.panel.adding ? "" : strip.panel.previous
                    adding: strip.panel.adding
                    canSetUp: false
                    onTyped: strip.panel.typed()
                    onSent: text => strip.panel.send(text)
                    onScrolled: up => answerView.scroll(up ? 40 - answerView.height : answerView.height - 40)
                }
            }
        }

        Item {
            id: choresLine
            implicitWidth: chores.length
            implicitHeight: chores.implicitHeight
            visible: strip.choresInLine
        }
        Part {
            id: ai
            room: strip.words(0, aiLabelSize.advanceWidth, Math.min(300, aiSize.advanceWidth))
            readonly property var current: providers.current
            readonly property bool fine: current.state === "ready" || current.state === "checking"
            visible: strip.panel.open && !strip.lacksAi && strip.tight < 2
            name: "ai"
            label: !current.id ? "" : !fine ? current.name : current.leavesPc ? qsTr("Your screen goes to") : qsTr("Your screen stays")
            words: !current.id ? "" : !fine ? current.status : current.leavesPc ? current.name : qsTr("on this PC, with %1").arg(current.name)
            labelInk: fine ? Look.quiet : strip.gold
        }
        // What a key would do right now, or a button that is only a drawing.
        Words {
            id: hint
            objectName: "hint"
            // On two lines the second begins at the last word that didn't fit on the first.
            readonly property int room: Math.max(190, Math.ceil(keysSize.advanceWidth * (strip.width >= 1600 ? 1 : 0.68)) + 1)
            Layout.preferredWidth: room
            visible: strip.panel.open && strip.tight < 1
            text: {
                for (const one of [talk, sidebar, gear, close])
                    if (one.hovered || one.visualFocus)
                        return one.text;
                // The keys only do that while they come here.
                return !assistant.wantsKeyboard ? "" : entry.text !== "" ? keysSize.text
                    : strip.panel.previous !== "" ? qsTr("↑ for your last request") : assistant.listening ? "" : qsTr("Escape closes this");
            }
            maximumLineCount: 2
            color: Look.quiet
            font.pixelSize: Look.small
        }

        // Keeps what is on the right there.
        Item {
            Layout.fillWidth: true
            Layout.preferredWidth: 0
            visible: !strip.typing && !strip.panel.asking
        }

        PanelDebug {
            objectName: "debugging"
            Layout.fillWidth: false
            Layout.maximumWidth: strip.tight < 1 && strip.panel.open ? 600 : 290
            visible: debugLog.on
            brief: strip.tight >= 1 || !strip.panel.open
            wordless: strip.tight >= 2
            edged: true
            onOpened: assistant.hide()
        }

        RowLayout {
            spacing: 8
            visible: !strip.panel.asking

            PushButton {
                id: more
                objectName: "more"
                readonly property bool wanted: strip.panel.working && !strip.panel.adding
                visible: wanted
                implicitHeight: 36
                sign: "plus"
                text: qsTr("Add instruction")
                wordless: strip.tight >= 5
                onClicked: {
                    strip.panel.adding = true;
                    // Whether the keyboard can be here now is the assistant's to say.
                    assistant.show();
                    entry.focusField();
                }
            }
            PushButton {
                id: resume
                objectName: "resume"
                readonly property bool wanted: strip.paused
                visible: wanted
                implicitHeight: 36
                look: "main"
                sign: "play"
                text: qsTr("Go on")
                wordless: strip.tight >= 5
                onClicked: assistant.resume()
            }
            IconButton {
                id: pen
                objectName: "pen"
                readonly property bool wanted: strip.panel.hearing
                visible: wanted
                sign: "pen"
                text: qsTr("Type instead")
                onClicked: assistant.show()
            }
            // Nothing like the red Stop, which ends a task.
            PushButton {
                id: deaf
                objectName: "deaf"
                readonly property bool wanted: strip.panel.hearing
                visible: wanted
                implicitHeight: 36
                sign: "muted"
                text: qsTr("Stop listening")
                wordless: strip.tight >= 5
                onClicked: assistant.listen(false)
            }
            PushButton {
                id: run
                objectName: "run"
                readonly property bool wanted: strip.typing
                visible: wanted
                enabled: entry.text.trim() !== ""
                implicitHeight: 36
                // Not the brightest thing here while there is nothing to send.
                look: enabled ? "main" : "plain"
                ink: enabled ? theme.accentForeground : Look.quiet
                opacity: 1
                sign: "send"
                text: qsTr("Run")
                wordless: strip.tight >= 5
                onClicked: strip.panel.send(entry.text.trim())
            }
            IconButton {
                id: sidebar
                objectName: "sidebar"
                visible: settings.sidebar && gear.visible
                enabled: !strip.talking
                sign: "sidebar"
                text: qsTr("Show the steps in a window")
                onClicked: strip.panel.sidebarWanted()
            }
            IconButton {
                id: gear
                objectName: "gear"
                // Not in the way of the one thing the user is about to say.
                visible: !strip.panel.adding || strip.tight < 5
                enabled: !strip.talking
                sign: "gear"
                text: qsTr("Settings")
                onClicked: strip.panel.openSettings()
            }
            IconButton {
                id: close
                objectName: "close"
                readonly property bool wanted: strip.typing || strip.talking || strip.panel.hearing
                visible: wanted
                sign: "close"
                text: strip.panel.adding ? qsTr("Never mind") : qsTr("Take this strip away")
                onClicked: {
                    if (!strip.panel.adding) {
                        assistant.putAway();
                        return;
                    }
                    strip.panel.adding = false;
                    assistant.hide();
                }
            }
            // The last of them, so that nothing that comes and goes pushes it away or
            // gets under the pointer in its place.
            PushButton {
                id: stop
                objectName: "stop"
                readonly property bool wanted: strip.panel.working || strip.paused
                visible: wanted
                implicitHeight: 36
                sign: "stop"
                text: qsTr("Stop")
                ink: Look.stop
                onClicked: assistant.stop()
            }
        }
    }

    // One of each, wherever there is room for it: what was read, armed or chosen
    // stays so when the monitor gets another size.
    PanelQuestion {
        id: question
        objectName: "question"
        parent: strip.flat ? questionLine : questionPlace
        anchors.fill: parent
        flat: strip.flat
        asked: strip.visible && strip.panel.asking ? assistant.confirmation : ({})
        onAnswered: yes => assistant.confirm(yes)
    }
    GridLayout {
        id: chores
        readonly property bool wanted: strip.panel.open && (clearing.wanted || awaiting.wanted)
        // On one line.
        readonly property real length: (clearing.wanted ? clearing.spelledOut : 0) + (awaiting.wanted ? Math.min(460, awaiting.spelledOut) : 0) + (clearing.wanted && awaiting.wanted ? 8 : 0)

        parent: strip.choresInLine ? choresLine : choresPlace
        anchors.left: parent.left
        columns: strip.choresInLine ? 2 : 1
        columnSpacing: 8
        rowSpacing: 8

        PushButton {
            id: clearing
            objectName: "clearMarks"
            // Marks stay when the panel closes, so also when it is opened again.
            readonly property bool wanted: assistant.marks.length > 0
            visible: wanted
            sign: "close"
            text: qsTr("Clear the marks")
            onClicked: assistant.clearMarks()
        }
        PushButton {
            id: awaiting
            objectName: "stopAwaiting"
            readonly property bool wanted: assistant.awaited !== ""
            visible: wanted
            sign: "close"
            text: qsTr("Don't tell me about %1").arg(assistant.awaited)
            widest: strip.choresInLine ? 410 : hang.column - 90
            onClicked: assistant.stopAwaiting()
        }
    }

    // The keyboard comes back with a click, see PanelBox.
    Item {
        anchors.fill: parent
        TapHandler {
            enabled: strip.panel.open && !assistant.wantsKeyboard
            onPressedChanged: {
                if (pressed)
                    assistant.show();
            }
        }
    }

    Thread {
        objectName: "thread"
        width: parent.width
        running: strip.visible && strip.panel.visible && (strip.panel.working || strip.panel.state === "transcribing")
        remaining: strip.panel.asking && question.hurries ? question.remaining : -1
    }
}
