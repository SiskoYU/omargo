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
    readonly property var marks: assistant.marks.filter(mark => belongs(mark)).map(mark => ({
        shape: mark.shape || "box", color: mark.color || "", x: mark.x - corner.x, y: mark.y - corner.y, width: mark.width || 0,
        height: mark.height || 0, label: mark.listed ? "" : mark.label || "", number: mark.number || 0,
        pen: mark.shape !== "pen" ? null : {
            line: (mark.line || []).map(at => ({ x: at.x - corner.x, y: at.y - corner.y })), thick: mark.thick || 5, closed: mark.closed || false,
            filled: mark.filled || false, straight: mark.straight || false, arrow: mark.arrow || false, begins: mark.begins || 0, takes: mark.takes || 0
        },
        model: mark.shape === "model" ? mark.model : null, id: mark.id || 0
    }))
    // Labels that go together at the side.
    readonly property var listed: assistant.marks.filter(mark => belongs(mark) && mark.listed && (mark.label || "") !== "")
    // Each mark by what it is. One that was here already stays as it is when another comes:
    // it isn't made anew, so nothing blinks or is drawn a second time.
    property var byKey: ({})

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
    visible: modelData.width > 0 && modelData.height > 0 && (pointerHere || marks.length > 0)

    LayerShell.Window.scope: "omargo-overlay"
    LayerShell.Window.layer: LayerShell.Window.LayerOverlay
    LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorBottom
                               | LayerShell.Window.AnchorLeft | LayerShell.Window.AnchorRight
    LayerShell.Window.exclusionZone: -1
    LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone

    function holds(x: real, y: real): bool {
        return x >= corner.x && y >= corner.y && x < corner.x + modelData.width && y < corner.y + modelData.height;
    }

    // On the monitor its middle is on, so that it is drawn once.
    function belongs(mark: var): bool {
        return holds(mark.x + (mark.width || 0) / 2, mark.y + (mark.height || 0) / 2);
    }

    function keyOf(mark: var): string {
        return mark.id > 0 ? mark.shape + mark.id : JSON.stringify([mark.shape, mark.color, mark.x, mark.y, mark.width, mark.height, mark.label, mark.number, mark.pen, mark.model]);
    }

    function follow() {
        const keys = [], now = {};
        for (const mark of marks) {
            let key = keyOf(mark);
            while (now[key])
                key += "+";
            keys.push(key);
            // Only a model can change and still be the same one.
            now[key] = byKey[key] && mark.shape !== "model" ? byKey[key] : mark;
        }
        for (let i = rows.count - 1; i >= 0; --i)
            if (!now[rows.get(i).key])
                rows.remove(i);
        // What goes is still asked about for a moment.
        byKey = Object.assign({}, byKey, now);
        keys.forEach((key, i) => {
            let at = i;
            while (at < rows.count && rows.get(at).key !== key)
                ++at;
            if (at === rows.count)
                rows.insert(i, { key: key });
            else if (at !== i)
                rows.move(at, i, 1);
        });
        forgotten.keep = now;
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
    Component.onCompleted: follow()
    onWidthChanged: soon.restart()
    onHeightChanged: soon.restart()
    onTakenChanged: if (taken > cleared) soon.restart()
    // Goes with the overlay when its monitor does, which Qt.callLater() doesn't.
    Timer {
        id: soon
        interval: 0
        onTriggered: {
            overlay.byKey = forgotten.keep;
            overlay.arrange();
        }
    }
    QtObject {
        id: forgotten
        property var keep: ({})
    }
    ListModel { id: rows }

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
