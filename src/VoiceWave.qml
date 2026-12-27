import QtQuick

// What the microphone hears, the newest at the end. It moves only when the
// voice reports a level, so silence and a closed panel cost nothing.
Item {
    id: wave

    property bool live: false
    property real level: 0
    property var heard: []
    readonly property int bars: 32

    implicitWidth: bars * 5 - 2
    implicitHeight: 28

    onLiveChanged: heard = []

    Connections {
        target: voice
        enabled: wave.live
        function onLevelChanged() {
            wave.heard = wave.heard.concat(voice.level).slice(-wave.bars);
        }
    }

    Repeater {
        model: wave.bars

        Rectangle {
            required property int index
            readonly property real loud: wave.heard[index - wave.bars + wave.heard.length] || 0

            x: index * 5
            anchors.verticalCenter: parent.verticalCenter
            width: 3
            // Loudness as an ear has it: soft speech shows too.
            height: Math.max(3, Math.round(Math.sqrt(loud) * wave.height))
            radius: Math.min(1.5, theme.radius)
            color: loud > 0 ? theme.accent : Look.edge
        }
    }
}
