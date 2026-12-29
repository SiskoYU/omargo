import QtQuick
import QtQuick.Layouts

// All there is to see while Omargo listens and nothing else is going on, for
// who has no icon in the bar to show it.
RowLayout {
    id: hearing

    property string line
    signal stopped()

    // It hears everything, but goes by little of it or nothing.
    readonly property bool aloof: voice.obstacle !== "" || assistant.nameFirst

    spacing: 12

    Icon {
        name: "microphone"
        size: 18
        color: hearing.aloof ? Look.quiet : theme.accent
    }
    Words {
        objectName: "listens"
        Layout.fillWidth: true
        visible: !wave.visible
        text: hearing.line
        maximumLineCount: 1
        color: hearing.aloof ? Look.quiet : Look.text
    }
    VoiceWave {
        id: wave
        Layout.fillWidth: true
        visible: live
        live: hearing.visible && voice.speaking && !assistant.nameFirst
    }
    IconButton {
        objectName: "deaf"
        sign: "close"
        text: qsTr("Stop listening")
        onClicked: hearing.stopped()
    }
}
