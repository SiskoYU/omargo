import QtQuick
import "Marks.js" as Marks

// What goes over the screen together, as far as it is on this monitor. It was drawn once and
// is only put somewhere else, by the clock: so on the next monitor it is right where it has
// to be, and when more is drawn beside it, it goes on.
Item {
    id: moving

    // {way, marks}, with the marks around the middle of them all.
    required property var group
    // Of this monitor, in the global layout.
    required property rect area
    property bool over: false
    property bool here: false
    // There is nothing of it on this monitor any more.
    readonly property bool gone: over && !here
    property real flip: 1
    // Each of them by its number. When one of them changes the others stay as they are.
    property var byKey: ({})

    objectName: "moving"
    visible: here

    function take() {
        const keys = [], now = {};
        for (const mark of group.marks) {
            let key = "" + mark.id;
            while (now[key])
                key += "+";
            keys.push(key);
            // Only a model can change and still be the same one.
            now[key] = byKey[key] && mark.shape !== "model" ? byKey[key] : mark;
        }
        byKey = Object.assign({}, byKey, now);
        Marks.follow(rows, keys);
    }
    function follow() {
        const at = group.way.at(Date.now(), area);
        // Nothing of it is here: then this monitor has nothing to draw.
        if (at.here) {
            x = at.x - area.x;
            y = at.y - area.y;
            rotation = at.turned;
            scale = at.size;
            flip = at.flip;
        }
        here = at.here;
        over = at.over;
    }
    function arrange() {
        const items = [];
        for (let i = 0; i < repeater.count; ++i)
            items.push(repeater.itemAt(i));
        // It takes its words along, so they don't have to stay on the monitor.
        const far = 100000;
        const places = Marks.arrange(items.map(item => item.mark), items.map(item => item.plateSize), { left: -far, top: -far, width: far, height: far });
        items.forEach((item, i) => item.place = places[i]);
    }

    transformOrigin: Item.TopLeft
    onGroupChanged: {
        take();
        follow();
        soon.restart();
    }
    Component.onCompleted: {
        take();
        follow();
        arrange();
    }

    FrameAnimation {
        running: !moving.over
        onTriggered: moving.follow()
    }

    Timer {
        id: soon
        interval: 0
        onTriggered: moving.arrange()
    }
    ListModel { id: rows }

    Repeater {
        id: repeater
        model: rows
        MarkItem {
            required property string key
            mark: moving.byKey[key]
            moves: true
            sideways: moving.group.way.sideways
            passing: !moving.over
            flip: moving.flip
        }
    }
}
