import QtQuick
import org.kde.layershell 1.0 as LayerShell
import "Marks.js" as Marks

// Everything Omargo draws over one monitor: its pointer, and the marks that show
// where to look. Clicks fall straight through it, and it is there only while
// there is something to draw.
Window {
    id: overlay

    required property var modelData

    // Positions come in the global layout; a window starts at its monitor's corner.
    readonly property point corner: Qt.point(modelData.virtualX, modelData.virtualY)
    readonly property bool pointerHere: assistant.pointerVisible && holds(assistant.pointer.x, assistant.pointer.y)
    readonly property var marks: assistant.marks.filter(mark => belongs(mark)).map(mark => ({
        shape: mark.shape || "box", color: mark.color || "", x: mark.x - corner.x, y: mark.y - corner.y, width: mark.width || 0,
        height: mark.height || 0, label: mark.label || "", number: mark.number || 0
    }))
    // The marks that were here already: they stay as they are when another comes.
    property var known: []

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
    visible: pointerHere || marks.length > 0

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

    // Written out field by field: a mark that comes back from its item has them
    // in another order.
    function written(mark: var): string {
        return JSON.stringify([mark.shape, mark.color, mark.x, mark.y, mark.width, mark.height, mark.label, mark.number]);
    }

    function arrange() {
        const items = [];
        for (let i = 0; i < repeater.count; ++i)
            items.push(repeater.itemAt(i));
        const places = Marks.arrange(marks, items.map(item => item.plateSize), { width: width, height: height });
        items.forEach((item, i) => {
            item.fresh = known.indexOf(written(item.mark)) < 0;
            item.place = places[i];
        });
        known = marks.map(written);
    }

    onMarksChanged: Qt.callLater(arrange)
    onWidthChanged: Qt.callLater(arrange)
    onHeightChanged: Qt.callLater(arrange)

    // It starts out where it is, instead of flying in from the corner.
    onPointerHereChanged: {
        companion.following = false;
        if (pointerHere)
            Qt.callLater(() => companion.following = true);
    }

    Repeater {
        id: repeater
        model: overlay.marks
        MarkItem {
            required property var modelData
            mark: modelData
        }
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
        property bool following: false

        visible: overlay.pointerHere
        // Just off the spot, or the real pointer would cover it.
        x: assistant.pointer.x - overlay.corner.x + 6
        y: assistant.pointer.y - overlay.corner.y + 8
        Behavior on x { enabled: companion.following; SmoothedAnimation { velocity: -1; duration: 120 } }
        Behavior on y { enabled: companion.following; SmoothedAnimation { velocity: -1; duration: 120 } }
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
