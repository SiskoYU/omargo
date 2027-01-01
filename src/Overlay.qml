import QtQuick
import org.kde.layershell 1.0 as LayerShell
import "Marks.js" as Marks

// Everything Omargo draws over one monitor: its pointer, and the marks that show
// where to look. Clicks fall straight through it, and it is there only while
// there is something to draw.
Window {
    id: overlay

    required property var modelData
    // How much of the monitor's top the strip takes, where no label goes.
    property int taken: 0
    // What it was when the labels got their places. With less of it they stay there.
    property int cleared: 0

    // Positions come in the global layout; a window starts at its monitor's corner.
    readonly property point corner: Qt.point(modelData.virtualX, modelData.virtualY)
    readonly property bool pointerHere: assistant.pointerVisible && holds(assistant.pointer.x, assistant.pointer.y)
    readonly property rect area: Qt.rect(corner.x, corner.y, modelData.width, modelData.height)
    readonly property var marks: assistant.marks.filter(mark => !mark.way && belongs(mark)).map(mark => seenFrom(mark, corner))
    // What goes over this monitor, some time: each {way, marks}, for all that goes together.
    readonly property var travels: {
        const found = {};
        for (const mark of assistant.marks) {
            if (!mark.way || !mark.way.reaches(area))
                continue;
            if (!found[mark.way.id])
                found[mark.way.id] = { way: mark.way, marks: [] };
            found[mark.way.id].marks.push(seenFrom(mark, mark.way.middle));
        }
        return Object.values(found);
    }
    // Labels that go together at the side.
    readonly property var listed: assistant.marks.filter(mark => belongs(mark) && mark.listed && (mark.label || "") !== "")
    // Each mark by what it is. One that was here already stays as it is when another comes:
    // it isn't made anew, so nothing blinks or is drawn a second time.
    property var byKey: ({})
    // How much of what goes over this monitor is still to come, or there.
    property int going: 0
    // Something is drawn here. Not false for the moment in which one thing takes the place of
    // another, for then the whole overlay would go and come back.
    property bool drawing: false

    objectName: "overlay"
    title: "Omargo"
    screen: modelData
    // Without its place Qt takes it for a window at 0,0, and shows it on the
    // monitor that is there, whatever the screen above says.
    x: modelData.virtualX
    y: modelData.virtualY
    width: modelData.width
    height: modelData.height
    color: "transparent"
    flags: Qt.FramelessWindowHint | Qt.WindowTransparentForInput | Qt.WindowDoesNotAcceptFocus
    // Qt makes up a monitor without a size when the last one goes; see Panel.choose().
    visible: modelData.width > 0 && modelData.height > 0 && (pointerHere || drawing)

    LayerShell.Window.scope: "omargo-overlay"
    LayerShell.Window.layer: LayerShell.Window.LayerOverlay
    LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom
                               | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
    LayerShell.Window.exclusionZone: -1
    LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone

    function holds(x: real, y: real): bool {
        return x >= corner.x && y >= corner.y && x < corner.x + modelData.width && y < corner.y + modelData.height;
    }

    function seenFrom(mark: var, from: point): var {
        return {
            shape: mark.shape || "box", color: mark.color || "", x: mark.x - from.x, y: mark.y - from.y, width: mark.width || 0,
            height: mark.height || 0, label: mark.listed ? "" : mark.label || "", number: mark.number || 0,
            pen: mark.shape !== "pen" ? null : {
                line: (mark.line || []).map(at => ({ x: at.x - from.x, y: at.y - from.y })), thick: mark.thick || 5, closed: mark.closed || false,
                filled: mark.filled || false, straight: mark.straight || false, arrow: mark.arrow || false, begins: mark.begins || 0, takes: mark.takes || 0
            },
            model: mark.shape === "model" ? mark.model : null, id: mark.id || 0
        };
    }

    // On the monitor its middle is on, so that it is drawn once.
    function belongs(mark: var): bool {
        return holds(mark.x + (mark.width || 0) / 2, mark.y + (mark.height || 0) / 2);
    }

    function keyOf(mark: var): string {
        return mark.id > 0 ? mark.shape + mark.id : JSON.stringify([mark.shape, mark.color, mark.x, mark.y, mark.width, mark.height, mark.label, mark.number, mark.pen, mark.model]);
    }

    // By its number, all that they see here. The marks that stand still change before those
    // that go do, so what has just left the one is still counted for the other.
    function shown(): var {
        const ids = forgotten.there;
        for (let i = 0; i < rows.count; ++i)
            ids.add(byKey[rows.get(i).key].id);
        for (let i = 0; i < moving.count; ++i)
            if (moving.itemAt(i) && moving.itemAt(i).here)
                moving.itemAt(i).group.marks.forEach(mark => ids.add(mark.id));
        ids.delete(0);
        return ids;
    }

    function follow() {
        const keys = [], now = {}, goes = [], there = shown();
        for (const group of travels) {
            const key = "way" + group.way.id;
            goes.push(key);
            now[key] = { way: group.way, marks: group.marks.map(mark => Object.assign({ there: there.has(mark.id) }, mark)) };
        }
        for (const mark of marks) {
            let key = keyOf(mark);
            while (now[key])
                key += "+";
            keys.push(key);
            // Only a model can change and still be the same one.
            now[key] = byKey[key] && mark.shape !== "model" ? byKey[key] : mark;
        }
        // What goes is still asked about for a moment.
        byKey = Object.assign({}, byKey, now);
        Marks.follow(rows, keys);
        Marks.follow(ways, goes);
        count();
        forgotten.keep = now;
        soon.restart();
    }

    function count() {
        let all = 0;
        for (let i = 0; i < moving.count; ++i)
            if (moving.itemAt(i) && !moving.itemAt(i).gone)
                ++all;
        going = all;
        if (rows.count > 0 || going > 0)
            drawing = true;
        else
            soon.restart();
    }

    function arrange() {
        const items = [];
        cleared = taken;
        for (let i = 0; i < repeater.count; ++i)
            items.push(repeater.itemAt(i));
        const places = Marks.arrange(items.map(item => item.mark), items.map(item => item.plateSize), { width: width, height: height, top: taken });
        items.forEach((item, i) => item.place = places[i]);
    }

    onMarksChanged: follow()
    onTravelsChanged: follow()
    Component.onCompleted: follow()
    onWidthChanged: soon.restart()
    onHeightChanged: soon.restart()
    onTakenChanged: if (taken > cleared) soon.restart()
    // Goes with the overlay when its monitor does, which Qt.callLater() doesn't.
    Timer {
        id: soon
        interval: 0
        onTriggered: {
            overlay.drawing = rows.count > 0 || overlay.going > 0;
            overlay.byKey = forgotten.keep;
            forgotten.there = new Set();
            overlay.arrange();
        }
    }
    QtObject {
        id: forgotten
        property var keep: ({})
        property var there: new Set()
    }
    ListModel { id: rows }
    ListModel { id: ways }

    // How many frames there were since the arrow came here. The first can be from
    // just before that, and the second is on the screen once there is a third.
    property int frames: 0
    onPointerHereChanged: frames = 0
    Connections {
        target: overlay
        enabled: overlay.pointerHere && overlay.frames < 3
        function onFrameSwapped() {
            if (++overlay.frames < 3)
                overlay.update();
            else
                assistant.pointerDrawn(Qt.rect(overlay.corner.x, overlay.corner.y, overlay.modelData.width, overlay.modelData.height));
        }
    }

    Repeater {
        id: repeater
        model: rows
        MarkItem {
            required property string key
            mark: overlay.byKey[key]
        }
    }

    Repeater {
        id: moving
        model: ways
        MovingMarks {
            required property string key
            group: overlay.byKey[key]
            area: overlay.area
            onGoneChanged: overlay.count()
        }
    }

    MarkList {
        id: list
        objectName: "markList"
        entries: overlay.listed
        readonly property var place: Marks.aside(overlay.marks, { width: width, height: height }, { width: overlay.width, height: overlay.height, top: overlay.taken })
        x: place.x
        y: place.y
    }

    Rectangle {
        id: ripple
        objectName: "ripple"
        width: 48
        height: 48
        radius: 24
        color: "transparent"
        border.width: 3
        border.color: theme.accent
        opacity: 0
        visible: opacity > 0

        ParallelAnimation {
            id: rippling
            NumberAnimation { target: ripple; property: "scale"; from: 0.2; to: 1; duration: 280; easing.type: Easing.OutCubic }
            NumberAnimation { target: ripple; property: "opacity"; from: 1; to: 0; duration: 280; easing.type: Easing.InQuad }
        }
    }

    Companion {
        id: companion
        objectName: "companion"

        visible: overlay.pointerHere
        // Not before it shows, or it would be big at once on a slow start.
        grown: overlay.frames > 0 && !assistant.pointerLeaving
        // Right on the spot, and never behind: this is the pointer now.
        x: assistant.pointer.x - overlay.corner.x
        y: assistant.pointer.y - overlay.corner.y
    }

    Timer {
        id: letGo
        interval: 120
        onTriggered: companion.pressed = false
    }

    Connections {
        target: assistant
        enabled: overlay.pointerHere
        function onPressed() {
            ripple.x = assistant.pointer.x - overlay.corner.x - ripple.width / 2;
            ripple.y = assistant.pointer.y - overlay.corner.y - ripple.height / 2;
            rippling.restart();
            companion.pressed = true;
            letGo.restart();
        }
    }
}
