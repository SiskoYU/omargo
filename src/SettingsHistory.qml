import QtQuick
import QtQuick.Layouts
import QtQuick.Templates as T
import "Signs.js" as Signs

// What Omargo did: the requests by day, the newest first, and of the chosen one
// what came of it, in the order it happened. With enough room those are beside
// each other; otherwise the request comes in the place of the list, with a way back.
Item {
    id: page

    readonly property bool both: Room.named
    // Without that room: the request is there, rather than the list.
    property bool opened: false
    property bool clearing: false
    readonly property bool empty: requests.count === 0

    // The chosen request. It stays the chosen one when others come above it.
    property string chosen
    property string asked
    property bool known: true
    property date askedAt

    // Beside the requests, for the bar that says how far the list is.
    readonly property int scrolling: 10
    // Of when a request was, and what came of it.
    readonly property int besideSize: Room.pick(14, 13, Look.small, Look.small)

    // The entries of each request, as they are in the list.
    property var groups: []
    property date now: new Date()

    ListModel { id: requests }
    ListModel { id: deeds }

    Component.onCompleted: refresh()
    Connections {
        target: history
        function onChanged() { page.refresh(); }
    }

    function refresh() {
        const found = [];
        let after = [];
        for (const entry of history.recent(200)) {
            after.unshift(entry);
            if (entry.kind !== "request")
                continue;
            found.push(after);
            after = [];
        }
        // The oldest may have lost its request.
        if (after.length > 0)
            found.push(after);
        groups = found;
        now = new Date();
        follow(requests, groups.map(group => {
            const first = group[0], last = group[group.length - 1], when = new Date(first.time);
            return { key: keyOf(group), asked: first.kind === "request" ? first.text : "", at: when.getTime(), day: when.toDateString(),
                     sign: group.length > 1 ? signOf(last, first) : "", came: group.length > 1 ? wordsIn(last, first).replace(/\s+/g, " ") : "" };
        }));
        if (empty) {
            chosen = "";
            opened = false;
            deeds.clear();
            return;
        }
        let at = groups.findIndex(group => keyOf(group) === chosen);
        // What went was the oldest, and what is left of it is the oldest now.
        if (at < 0 && chosen !== "") {
            at = groups.length - 1;
            chosen = keyOf(groups[at]);
        }
        choose(Math.max(0, at));
    }

    function choose(at: int) {
        const group = groups[at], first = group[0], another = keyOf(group) !== chosen;
        if (another)
            deeds.clear();
        list.currentIndex = at;
        chosen = keyOf(group);
        known = first.kind === "request";
        asked = known ? first.text : "";
        askedAt = new Date(first.time);
        follow(deeds, group.slice(known ? 1 : 0).map(entry => {
            const when = new Date(entry.time), outcome = entry.outcome && entry.outcome !== "ok" ? entry.outcome : "";
            return { key: when.getTime() + entry.kind + entry.text, kind: entry.kind, sign: signOf(entry, first), what: wordsIn(entry, first), app: entry.app || "", outcome: outcome, at: when.getTime() };
        }));
        if (another)
            deedList.toTop();
    }

    function keyOf(group: var): string {
        return group[0].kind === "request" ? new Date(group[0].time).getTime() + group[0].text : "earlier";
    }

    // Has the model say what the rows say, and leaves alone what it had already:
    // made again, the list would lose its place.
    function follow(model: ListModel, rows: var) {
        for (let i = 0; i < rows.length; ++i) {
            let at = i;
            while (at < model.count && model.get(at).key !== rows[i].key)
                ++at;
            if (at === model.count) {
                model.insert(i, rows[i]);
                continue;
            }
            if (at > i)
                model.remove(i, at - i);
            model.set(i, rows[i]);
        }
        if (model.count > rows.length)
            model.remove(rows.length, model.count - rows.length);
    }

    function dayName(when: date): string {
        const today = page.now, yesterday = new Date(today.getFullYear(), today.getMonth(), today.getDate() - 1);
        return when.toDateString() === today.toDateString() ? qsTr("Today")
             : when.toDateString() === yesterday.toDateString() ? qsTr("Yesterday")
             : when.toLocaleDateString(Qt.locale(), Locale.LongFormat);
    }

    function clock(at: real): string {
        return new Date(at).toLocaleTimeString(Qt.locale(), Locale.ShortFormat);
    }

    function words(entry: var): string {
        switch (entry.kind) {
        case "confirmed": return qsTr("You said yes: %1").arg(entry.text);
        case "declined": return qsTr("You said no: %1").arg(entry.text);
        case "unanswered": return qsTr("Not answered: %1").arg(entry.text);
        case "refused": return qsTr("Omargo wouldn't: %1").arg(entry.text);
        case "stopped": return entry.text || qsTr("Stopped");
        }
        return entry.text;
    }

    // What was stopped is written down with its request, which is there already.
    function wordsIn(entry: var, request: var): string {
        return entry.kind === "stopped" && entry.text === request.text ? qsTr("Stopped") : words(entry);
    }

    function signOf(entry: var, request: var): string {
        return entry.kind === "step" && entry.outcome && entry.outcome !== "ok" ? "warning" : Signs.of(entry.kind, wordsIn(entry, request) === qsTr("Stopped"));
    }

    // Mirrored where a line starts at the right.
    function at(x: real, wide: real, within: real): real {
        return LayoutMirroring.enabled ? within - x - wide : x;
    }

    function open(why: int) {
        opened = true;
        deedList.byMouse = why === Qt.MouseFocusReason;
        deedList.forceActiveFocus(why);
    }

    function back(why: int) {
        opened = false;
        list.byMouse = why === Qt.MouseFocusReason;
        list.forceActiveFocus(why);
    }

    function keepAll(why: int) {
        clear.forceActiveFocus(why);
        clearing = false;
    }

    // What had the keyboard still has it when the window gets another size.
    onBothChanged: {
        if (!both)
            opened = detail.activeFocus;
        else if (goBack.activeFocus)
            deedList.forceActiveFocus(goBack.focusReason);
    }

    // Escape goes back to where one came from, before it closes the window.
    readonly property bool inside: clearing || detail.activeFocus
    Keys.onShortcutOverride: event => event.accepted = inside && event.key === Qt.Key_Escape
    Keys.onEscapePressed: event => {
        if (clearing)
            keepAll(Qt.TabFocusReason);
        else if (inside)
            back(Qt.TabFocusReason);
        else
            event.accepted = false;
    }

    // A long list of which only what is in sight is made. It keeps its place when
    // its lines get wider or higher.
    component Lines: ListView {
        id: lines

        // What was at the top, how far, and whether the chosen one was in sight.
        property int first: -1
        property real above: 0
        property bool seen: false
        // Its height until it got another.
        property real tall: 0

        function within(y: real): real {
            return Math.max(originY, Math.min(originY + contentHeight + bottomMargin - height, y));
        }
        function toTop() {
            forceLayout();
            contentY = originY;
        }
        function hold() {
            first = contentY <= originY ? -1 : indexAt(20, contentY + 1);
            above = first < 0 ? 0 : itemAtIndex(first).y - contentY;
            seen = currentItem !== null && currentItem.y + currentItem.height > contentY && currentItem.y < contentY + tall;
        }
        function putBack() {
            tall = height;
            forceLayout();
            if (first < 0) {
                contentY = originY;
            } else {
                positionViewAtIndex(first, ListView.Beginning);
                contentY = within(contentY - above);
            }
            if (seen)
                positionViewAtIndex(currentIndex, ListView.Contain);
        }

        activeFocusOnTab: true
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        acceptedButtons: Qt.NoButton
        keyNavigationEnabled: false
        highlightFollowsCurrentItem: false
        bottomMargin: Room.margin
        T.ScrollBar.vertical: ScrollLine {}
        function resized() {
            if (!settling.running)
                hold();
            settling.restart();
        }
        onWidthChanged: resized()
        onHeightChanged: resized()

        Timer {
            id: settling
            interval: 40
            onTriggered: lines.putBack()
        }
    }

    Item {
        id: side
        x: page.at(Room.margin, width, page.width)
        y: Room.top
        width: page.both && !page.empty ? Math.round(Math.max(230, Math.min(400, Room.across * 0.31))) : Room.across
        height: page.height - y
        visible: page.both || !page.opened

        // Asking is done under the title, where there is room for the question.
        Item {
            id: head
            width: parent.width
            height: page.clearing ? clear.y + clear.height + 8 : heading.height

            Words {
                id: heading
                x: page.at(0, width, parent.width)
                width: parent.width - (clear.visible && !page.clearing ? clear.width + 12 : 0)
                text: qsTr("History")
                font.pixelSize: Room.titleSize
                font.weight: Font.DemiBold
                Accessible.role: Accessible.Heading
            }
            Words {
                id: question
                objectName: "clearQuestion"
                x: page.at(0, width, parent.width)
                y: heading.height + 10
                width: Math.min(parent.width, Room.line)
                visible: page.clearing
                text: qsTr("Clear all of it? The debug log and the names Omargo learned stay.")
                font.pixelSize: Room.helpSize
                lineHeight: 1.15
            }
            RoomButton {
                id: keep
                objectName: "keepHistory"
                x: page.at(0, width, parent.width)
                y: clear.y
                visible: page.clearing
                text: qsTr("Keep it")
                onClicked: page.keepAll(focusReason)
            }
            RoomButton {
                id: clear
                objectName: "clearHistory"
                // Its end is that of the requests under it.
                x: page.at(page.clearing ? keep.width + 8 : parent.width - width - page.scrolling, width, parent.width)
                y: page.clearing ? question.y + question.height + 12 : Math.round((heading.height - height) / 2)
                visible: !page.empty
                text: qsTr("Clear")
                onClicked: {
                    if (page.clearing) {
                        history.clear();
                        // There is nothing here any more to have the keyboard.
                        nextItemInFocusChain().forceActiveFocus(focusReason);
                    } else {
                        keep.forceActiveFocus(Qt.TabFocusReason);
                    }
                    page.clearing = !page.clearing;
                }
                // The second click of two is no answer to what the first one made it ask.
                onDoubleClicked: {}
            }
        }

        Words {
            id: notice
            objectName: "noHistory"
            x: page.at(0, width, parent.width)
            y: head.height + 12
            width: Math.min(parent.width, Room.line)
            visible: page.empty || !settings.keepLog
            text: settings.keepLog ? qsTr("Nothing yet. What you ask, and what Omargo does with it, will be here.")
                : page.empty ? qsTr("The history is off, so nothing is written down. You can turn it on under Privacy.")
                : qsTr("The history is off, so nothing new comes here. You can turn it on under Privacy.")
            color: Look.quiet
            font.pixelSize: Room.helpSize
            lineHeight: 1.15
        }

        Lines {
            id: list
            objectName: "historyList"
            // The keyboard is shown only when a key put it here.
            property bool byMouse: false

            function step(by: int) {
                byMouse = false;
                page.choose(Math.max(0, Math.min(count - 1, currentIndex + by)));
                positionViewAtIndex(currentIndex, ListView.Contain);
            }

            y: (notice.visible ? notice.y + notice.height : head.height) + Room.space(4, 12)
            width: parent.width
            height: parent.height - y
            visible: !page.empty
            model: requests
            section.property: "day"
            Accessible.role: Accessible.List
            Accessible.name: qsTr("History")
            onActiveFocusChanged: if (!activeFocus) byMouse = false
            Keys.onPressed: event => {
                const some = Math.max(1, Math.floor(height / 80));
                const by = { [Qt.Key_Up]: -1, [Qt.Key_Down]: 1, [Qt.Key_PageUp]: -some, [Qt.Key_PageDown]: some,
                             [Qt.Key_Home]: -count, [Qt.Key_End]: count }[event.key];
                if (by !== undefined)
                    step(by);
                else if ([Qt.Key_Return, Qt.Key_Enter, Qt.Key_Space].includes(event.key))
                    page.open(Qt.TabFocusReason);
                else
                    return;
                event.accepted = true;
            }

            delegate: Item {
                id: line
                required property int index
                required property string asked
                required property real at
                required property string sign
                required property string came
                readonly property bool heads: ListView.previousSection !== ListView.section
                readonly property bool current: ListView.isCurrentItem && (page.both || list.activeFocus)
                readonly property color ink: current ? Look.readable(theme.accent, Look.hovered) : Look.text

                width: ListView.view.width - page.scrolling
                x: page.at(0, width, ListView.view.width)
                height: row.y + row.height + 2
                Accessible.role: Accessible.ListItem
                Accessible.name: [title.text, page.dayName(new Date(at)), page.clock(at), came].filter(text => text !== "").join(", ")
                Accessible.focusable: true
                Accessible.selected: ListView.isCurrentItem

                Words {
                    id: day
                    y: line.index > 0 ? 14 : 2
                    width: parent.width
                    visible: line.heads
                    text: page.dayName(new Date(line.at))
                    color: Look.quiet
                    font.pixelSize: Room.helpSize
                    font.weight: Font.Medium
                }
                Rectangle {
                    id: row
                    y: line.heads ? day.y + day.height + 6 : 0
                    width: parent.width
                    height: title.height + result.height + 23
                    radius: Look.smallRadius
                    color: line.current || pointed.hovered ? Look.hovered : Look.surface

                    HoverHandler { id: pointed }
                    TapHandler {
                        onTapped: {
                            page.choose(line.index);
                            if (page.both) {
                                list.byMouse = true;
                                list.forceActiveFocus(Qt.MouseFocusReason);
                            } else {
                                page.open(Qt.MouseFocusReason);
                            }
                        }
                    }
                    FocusRing {
                        anchors.margins: 0
                        visible: line.ListView.isCurrentItem && list.activeFocus && !list.byMouse
                    }
                    Words {
                        id: title
                        objectName: "request"
                        x: page.at(12, width, parent.width)
                        y: 10
                        width: parent.width - 24 - (onward.visible ? 22 : 0)
                        text: line.asked !== "" ? line.asked.replace(/\s+/g, " ") : qsTr("The rest of an earlier request")
                        maximumLineCount: 2
                        color: line.ink
                        font.pixelSize: Room.controlSize
                        font.weight: Font.Medium
                    }
                    Item {
                        id: result
                        x: title.x
                        y: title.y + title.height + 3
                        width: title.width
                        height: time.height

                        Words {
                            id: time
                            x: page.at(0, width, parent.width)
                            text: page.clock(line.at)
                            color: Look.quiet
                            font.pixelSize: page.besideSize
                            font.features: { "tnum": 1 }
                        }
                        Icon {
                            id: sign
                            x: page.at(time.width + 10, width, parent.width)
                            anchors.verticalCenter: parent.verticalCenter
                            name: line.sign
                            size: 12
                            color: line.sign === "check" ? Look.good : Look.quiet
                        }
                        Words {
                            objectName: "came"
                            readonly property int start: time.width + 28
                            x: page.at(start, width, parent.width)
                            width: parent.width - start
                            text: line.came
                            maximumLineCount: 1
                            color: Look.quiet
                            font.pixelSize: page.besideSize
                        }
                    }
                    Icon {
                        id: onward
                        x: page.at(parent.width - width - 10, width, parent.width)
                        anchors.verticalCenter: parent.verticalCenter
                        visible: !page.both
                        name: page.LayoutMirroring.enabled ? "back" : "next"
                        size: 14
                        color: Look.quiet
                    }
                }
            }
        }
    }

    Rectangle {
        x: page.at(Room.margin + side.width + detail.gutter / 2, width, page.width)
        y: Room.top
        width: 1
        height: page.height - 2 * Room.top
        visible: detail.visible && page.both
        color: Look.line
    }

    FocusScope {
        id: detail
        readonly property int gutter: Room.wide ? 64 : 44
        readonly property int start: Room.margin + (page.both ? side.width + gutter : 0)
        x: page.at(start, width, page.width)
        y: Room.top
        width: Room.margin + Room.across - start
        height: page.height - y
        visible: !page.empty && (page.both || page.opened)

        RoomButton {
            id: goBack
            objectName: "backToHistory"
            x: page.at(0, width, parent.width)
            visible: !page.both
            sign: page.LayoutMirroring.enabled ? "next" : "back"
            text: qsTr("Back")
            onClicked: page.back(focusReason)
        }

        Lines {
            id: deedList
            objectName: "deeds"
            property bool byMouse: false

            function scroll(by: real) {
                byMouse = false;
                contentY = within(contentY + by);
            }

            y: page.both ? 0 : goBack.height + 12
            width: parent.width
            height: parent.height - y
            focus: true
            currentIndex: -1
            model: deeds
            Accessible.role: Accessible.List
            Accessible.name: page.asked
            onActiveFocusChanged: if (!activeFocus) byMouse = false
            Keys.onPressed: event => {
                const by = { [Qt.Key_Up]: -60, [Qt.Key_Down]: 60, [Qt.Key_PageUp]: 60 - height, [Qt.Key_PageDown]: height - 60,
                             [Qt.Key_Home]: -contentHeight, [Qt.Key_End]: contentHeight }[event.key];
                if (by === undefined)
                    return;
                scroll(by);
                event.accepted = true;
            }

            header: Item {
                width: ListView.view.width
                height: when.y + when.height + Room.space(12, 24)

                Words {
                    id: what
                    objectName: "chosenRequest"
                    // Something long to say is easier to read at the size of a text.
                    readonly property bool brief: page.asked.length < 120
                    width: Math.min(parent.width - 10, Room.line)
                    x: page.at(0, width, parent.width)
                    text: page.known ? page.asked : qsTr("The rest of an earlier request")
                    font.pixelSize: brief ? Room.pick(24, 20, 18, 17) : Room.labelSize
                    font.weight: brief ? Font.DemiBold : Font.Medium
                    lineHeight: brief ? 1 : 1.15
                    Accessible.role: Accessible.Heading
                }
                Words {
                    id: when
                    objectName: "chosenTime"
                    y: what.height + 6
                    width: what.width
                    x: what.x
                    text: qsTr("%1 at %2").arg(page.dayName(page.askedAt)).arg(page.clock(page.askedAt))
                          + (page.known ? "" : "\n" + qsTr("What you asked then isn't in the history any more, or never was."))
                    color: Look.quiet
                    font.pixelSize: Room.helpSize
                    lineHeight: 1.15
                }
            }

            delegate: Item {
                id: deed
                required property int index
                required property string kind
                required property string sign
                required property string what
                required property string app
                required property string outcome
                required property real at
                readonly property int edge: Room.wide ? 26 : 22

                width: ListView.view.width
                height: told.height + about.height + 3 + Room.space(12, 20)

                Rectangle {
                    id: mark
                    x: page.at(0, width, parent.width)
                    width: deed.edge
                    height: width
                    radius: theme.radius > 0 ? width / 2 : 0
                    color: Look.raised
                    Icon {
                        anchors.centerIn: parent
                        name: deed.sign
                        size: 12
                        color: deed.sign === "check" ? Look.good : deed.sign === "warning" ? Look.text : Look.quiet
                    }
                }
                // On to what came after it.
                Rectangle {
                    x: mark.x + Math.round(mark.width / 2)
                    y: mark.height + 3
                    width: 1
                    height: parent.height - y - 3
                    visible: deed.index < deeds.count - 1
                    color: Look.line
                }
                Words {
                    id: told
                    x: page.at(deed.edge + 12, width, parent.width)
                    y: 2
                    width: Math.min(parent.width - deed.edge - 22, Room.line)
                    text: deed.what
                    font.pixelSize: Room.controlSize
                    font.weight: deed.kind === "answer" ? Font.Normal : Font.Medium
                    lineHeight: 1.15
                }
                Words {
                    id: about
                    objectName: "deedAbout"
                    x: told.x
                    y: told.y + told.height + 2
                    width: told.width
                    text: [deed.outcome, deed.app, page.clock(deed.at)].filter(text => text !== "").join(" · ")
                    color: Look.quiet
                    font.pixelSize: Math.min(13, Room.helpSize)
                    font.features: { "tnum": 1 }
                }
            }
        }
        // Around the list, which would cut it off.
        FocusRing {
            anchors.fill: deedList
            anchors.margins: -8
            anchors.topMargin: -6
            anchors.bottomMargin: 4
            visible: deedList.activeFocus && !deedList.byMouse
        }
    }
}
