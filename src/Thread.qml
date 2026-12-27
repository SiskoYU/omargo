import QtQuick

// The line along the panel's top edge: it runs while Omargo is busy, and is
// the time left while a question waits.
Item {
    id: thread

    property bool running: false
    // 0 to 1, or less than 0 for no time to show.
    property real remaining: -1

    height: 2
    clip: true

    Rectangle {
        id: runner
        visible: thread.running
        width: parent.width * 0.3
        height: parent.height
        color: theme.accent

        // Runs on the render thread, so it stays even while the rest is busy.
        XAnimator {
            target: runner
            running: thread.running && thread.width > 0
            from: -runner.width
            to: thread.width
            duration: 1400
            loops: Animation.Infinite
            easing.type: Easing.InOutSine
        }
    }
    Rectangle {
        objectName: "timeLeft"
        visible: thread.remaining >= 0
        anchors.left: parent.left
        width: parent.width * Math.max(0, thread.remaining)
        height: parent.height
        color: theme.accent
    }
}
