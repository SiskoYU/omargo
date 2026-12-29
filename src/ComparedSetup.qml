import QtQuick
import QtQuick.Layouts

// How a model did at the made-up tasks when it was asked to work one way: what
// was counted, each on a line of its own, so that two of them beside each other
// can be read across.
Rectangle {
    id: compared

    // As compared() in providers.h has it.
    required property var score
    property string title
    property bool running: false
    // How much of it was on the graphics card is known of at least one of them.
    property bool placed: false
    readonly property int tasks: (score.points || 0) + (score.choices || 0)
    readonly property var lines: [
        { what: qsTr("Buttons hit in a picture"), count: qsTr("%1 of %2").arg(score.pointed || 0).arg(score.points || 0) },
        { what: qsTr("Requests about a control right"), count: qsTr("%1 of %2").arg(score.chosen || 0).arg(score.choices || 0) },
        { what: qsTr("Wrong"), count: String(score.missed || 0) },
        { what: qsTr("Without an answer in time"), count: String(score.timedOut || 0) },
        { what: qsTr("Each task"), count: qsTr("%1 seconds").arg(Number(score.seconds || 0).toLocaleString(Qt.locale(), "f", 1)) },
        { what: qsTr("On the graphics card"), count: score.onCard >= 0 ? qsTr("%1%").arg(score.onCard) : qsTr("Not known") }
    ]

    implicitWidth: 240
    implicitHeight: body.implicitHeight + 2 * body.y
    color: Look.surface
    radius: Look.smallRadius
    border.width: 1
    border.color: Look.line
    Accessible.role: Accessible.Grouping
    Accessible.name: title + (tasks === 0 ? "" : ": " + lines.filter((line, i) => placed || i < 5).map(line => line.what + " " + line.count).join(", "))

    ColumnLayout {
        id: body
        x: Room.pick(20, 16, 14, 12)
        y: Room.pick(16, 14, 12, 12)
        width: parent.width - 2 * x
        spacing: 6

        Words {
            Layout.fillWidth: true
            Layout.bottomMargin: 2
            text: compared.title
            font.pixelSize: Room.controlSize
            font.weight: Font.DemiBold
        }
        Words {
            Layout.fillWidth: true
            visible: compared.tasks === 0
            text: compared.running ? qsTr("Waiting for its turn") : qsTr("Not tried")
            color: Look.quiet
            font.pixelSize: Room.helpSize
        }
        Repeater {
            model: compared.lines.length
            RowLayout {
                id: line
                required property int index
                Layout.fillWidth: true
                visible: compared.tasks > 0 && (index < 5 || compared.placed)
                spacing: 12
                Words {
                    Layout.fillWidth: true
                    text: compared.lines[line.index].what
                    color: Look.quiet
                    font.pixelSize: Room.helpSize
                }
                Words {
                    Layout.maximumWidth: compared.width / 2
                    text: compared.lines[line.index].count
                    font.pixelSize: Room.helpSize
                    font.weight: Font.Medium
                }
            }
        }
    }
}
