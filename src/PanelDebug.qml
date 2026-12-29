import QtQuick
import QtQuick.Layouts

// Says that everything is being written down, for as long as it is.
RowLayout {
    id: recording

    // Only that it is on, for when there is no room or no hand for more.
    property bool brief: false
    // Not even in words, on a strip where there is no room for them.
    property bool wordless: false
    // On a line with other words, these would look like some more of them.
    property bool edged: false
    signal opened()

    spacing: 12

    Rectangle {
        Accessible.ignored: !recording.wordless
        Accessible.role: Accessible.StaticText
        Accessible.name: said.text
        Layout.leftMargin: 5
        Layout.rightMargin: 5
        implicitWidth: 8
        implicitHeight: 8
        radius: 4
        color: Look.inks.red
    }
    Words {
        id: said
        objectName: "debugOn"
        Layout.fillWidth: true
        visible: !recording.wordless
        text: debugLog.problem !== "" ? debugLog.problem : justMarked.running ? qsTr("Marked in the debug log") : qsTr("Keeping a log on this PC")
        maximumLineCount: recording.brief ? 1 : 3
        color: Look.quiet
        font.pixelSize: Look.small
    }
    PushButton {
        objectName: "notRight"
        visible: !recording.brief && debugLog.problem === ""
        implicitHeight: recording.edged ? 28 : 32
        look: recording.edged ? "plain" : "quiet"
        text: qsTr("Something went wrong")
        font.pixelSize: Look.small
        onClicked: debugLog.mark()
    }
    PushButton {
        objectName: "readLog"
        visible: !recording.brief && debugLog.path !== ""
        implicitHeight: recording.edged ? 28 : 32
        look: recording.edged ? "plain" : "quiet"
        text: qsTr("Open the log")
        font.pixelSize: Look.small
        onClicked: {
            Qt.openUrlExternally("file://" + debugLog.path);
            recording.opened();
        }
    }

    Timer {
        id: justMarked
        interval: 4000
    }
    Connections {
        target: debugLog
        function onMarkedChanged() {
            if (debugLog.marked > 0)
                justMarked.restart();
        }
    }
}
