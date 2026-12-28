import QtQuick
import QtQuick.Layouts

// All there is to see while Omargo listens and nothing else is going on, for
// who has no icon in the bar to show it.
RowLayout {
    id: hearing

    signal stopped()

    spacing: 12

    Icon {
        name: "microphone"
        size: 18
        color: voice.obstacle === "" ? theme.accent : Look.quiet
    }
    Words {
        objectName: "listens"
        Layout.fillWidth: true
        visible: !wave.visible
        text: voice.obstacle === "taken" ? qsTr("Another app uses the microphone")
            : voice.obstacle === "muted" ? qsTr("I hear nothing. Is your microphone on?") : qsTr("Listening. Just say it.")
        maximumLineCount: 1
        color: voice.obstacle === "" ? Look.text : Look.quiet
    }
    VoiceWave {
        id: wave
        Layout.fillWidth: true
        visible: live
        live: hearing.visible && voice.speaking
    }
    IconButton {
        objectName: "deaf"
        sign: "close"
        text: qsTr("Stop listening")
        onClicked: hearing.stopped()
    }
}
