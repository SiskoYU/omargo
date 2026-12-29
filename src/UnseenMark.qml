import QtQuick
import org.kde.layershell 1.0 as LayerShell

// Omargo hears what is said, and nothing else on the screen shows that: a small
// microphone in the corner of the monitor in use. It is only to be seen, and
// everything goes through it.
Window {
    id: mark

    readonly property var monitor: {
        const there = Application.screens.filter(screen => screen.width > 0 && screen.height > 0);
        return there.find(screen => screen.name === assistant.screen) || there[0] || null;
    }
    readonly property bool wanted: assistant.unseen && monitor !== null
    // A layer surface can't move to another monitor.
    property string shownOn

    function settle() {
        if (visible && (!wanted || monitor.name !== shownOn))
            visible = false;
        if (!wanted || visible)
            return;
        screen = monitor;
        x = monitor.virtualX;
        y = monitor.virtualY;
        shownOn = monitor.name;
        visible = true;
    }

    objectName: "unseenMark"
    title: "Omargo"
    width: 24
    height: 24
    color: "transparent"
    flags: Qt.FramelessWindowHint | Qt.WindowTransparentForInput | Qt.WindowDoesNotAcceptFocus
    visible: false

    LayerShell.Window.scope: "omargo-unseen"
    LayerShell.Window.layer: LayerShell.Window.LayerOverlay
    LayerShell.Window.anchors: LayerShell.Window.AnchorTop | LayerShell.Window.AnchorRight
    LayerShell.Window.margins.top: 4
    LayerShell.Window.margins.right: 4
    LayerShell.Window.exclusionZone: 0
    LayerShell.Window.keyboardInteractivity: LayerShell.Window.KeyboardInteractivityNone

    onWantedChanged: settle()
    onMonitorChanged: settle()
    Component.onCompleted: settle()

    Rectangle {
        anchors.fill: parent
        radius: Math.min(theme.radius, 12)
        color: Look.surface
        border.width: 1
        border.color: Look.edge

        Icon {
            anchors.centerIn: parent
            name: "microphone"
            size: 14
            color: Look.accentText
        }
    }
}
