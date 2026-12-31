import QtQuick
import QtQuick.Layouts

// Compares the AIs the user has: tick which, and see how soon each of them begins and what
// it did right. See speedreport.h.
SettingRow {
    id: compare

    required property var all
    required property string current
    property bool open: false
    readonly property var ais: speedReport.candidates
    readonly property var results: speedReport.results
    readonly property var now: speedReport.now
    readonly property bool running: speedReport.running
    // The bars are all on one scale, to the slowest there was.
    readonly property real most: results.reduce((most, one) => Math.max(most, one.slowest || 0), 0)
    // Something new to look at.
    signal grown(newest: Item)
    // The user takes this one.
    signal wanted(ai: string, model: string)

    whole: true
    line: true
    sign: "clock"
    title: qsTr("Compare your AIs")
    about: qsTr("Every model you tick gets the same eight made-up requests, the way yours go: press this, type that, find something in the picture. Then you see how soon each begins and what it did right. Nothing of yours is sent. It counts towards your plans like a few small requests, and with a key you pay for them.")

    end: RoomButton {
        objectName: "chooseModels"
        enabled: !compare.running
        look: "plain"
        text: compare.open ? qsTr("Close") : qsTr("Choose models")
        onClicked: {
            compare.open = !compare.open;
            if (!compare.open)
                return;
            speedReport.look();
            opening.restart();
        }
    }

    function seconds(value: real): string {
        return Number(value).toLocaleString(Qt.locale(), "f", 1);
    }
    function day(iso: string): string {
        const [year, month, date] = iso.split("-").map(Number);
        const then = new Date(year, month - 1, date);
        return then.toLocaleDateString(Qt.locale(), year === new Date().getFullYear() ? "d MMMM" : "d MMMM yyyy");
    }

    // It has its place a moment later.
    Timer {
        id: opening
        interval: 40
        onTriggered: compare.grown(compare)
    }

    ColumnLayout {
        objectName: "takePart"
        Layout.fillWidth: true
        visible: compare.open && !compare.running
        spacing: 14

        Repeater {
            // By number, so that news about them doesn't make them again.
            model: compare.ais.length
            ColumnLayout {
                id: ai
                required property int index
                readonly property var info: compare.ais[index] || ({ name: "", models: [] })
                Layout.fillWidth: true
                spacing: 6

                Words {
                    Layout.fillWidth: true
                    text: ai.info.kind === "local" ? qsTr("%1, on a server of your own: takes a few minutes for each").arg(ai.info.name)
                        : ai.info.id === "antigravity" ? qsTr("%1: some people wrote that Google blocked their account after they used it through another program").arg(ai.info.name)
                                                       : ai.info.name
                    color: Look.quiet
                    font.pixelSize: Room.helpSize
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: Math.max(1, Math.min(3, Math.floor(width / 250)))
                    columnSpacing: 8
                    rowSpacing: 8
                    uniformCellWidths: true
                    Repeater {
                        model: ai.info.models.length
                        ModelTick {
                            required property int index
                            readonly property var one: ai.info.models[index] || ({ key: "", name: "", about: "", picked: false })
                            objectName: "tick-" + one.key.replace("\n", "-")
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            text: one.name
                            about: one.about
                            checked: one.picked
                            onToggled: {
                                speedReport.pick(one.key, checked);
                                checked = Qt.binding(() => one.picked);
                            }
                        }
                    }
                }
            }
        }
        Words {
            Layout.fillWidth: true
            visible: compare.ais.length === 0
            text: qsTr("No AI is ready yet. Set one up first.")
            color: Look.quiet
            font.pixelSize: Room.helpSize
        }
        RowLayout {
            Layout.fillWidth: true
            visible: compare.ais.length > 0
            spacing: 14
            RoomButton {
                objectName: "startComparing"
                look: "main"
                sign: "play"
                enabled: speedReport.picked > 0
                text: qsTr("Compare")
                onClicked: {
                    speedReport.start();
                    opening.restart();
                }
            }
            Words {
                objectName: "howLong"
                Layout.fillWidth: true
                text: speedReport.picked === 0 ? qsTr("Tick at least one model.")
                    : speedReport.picked === 1 ? qsTr("One model. That takes about %1 min.").arg(speedReport.minutes)
                                               : qsTr("%1 models. That takes about %2 min.").arg(speedReport.picked).arg(speedReport.minutes)
                color: Look.quiet
                font.pixelSize: Room.helpSize
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        visible: compare.running
        spacing: 14
        RoomButton {
            objectName: "stopComparing"
            sign: "stop"
            text: qsTr("Stop")
            onClicked: speedReport.stop()
        }
        Words {
            objectName: "comparing"
            Layout.fillWidth: true
            text: !compare.running ? ""
                : compare.now.request > 0 ? qsTr("Model %1 of %2: %3 through %4, request %5 of %6").arg(compare.now.model).arg(compare.now.models).arg(compare.now.name).arg(compare.now.through).arg(compare.now.request).arg(compare.now.requests)
                                          : qsTr("Model %1 of %2: getting %3 ready").arg(compare.now.model).arg(compare.now.models).arg(compare.now.through)
            color: Look.quiet
            font.pixelSize: Room.helpSize
        }
    }

    ColumnLayout {
        objectName: "speeds"
        Layout.fillWidth: true
        Layout.topMargin: 6
        visible: compare.results.length > 0
        spacing: Room.pick(16, 14, 12, 12)

        Words {
            objectName: "speedAdvice"
            Layout.fillWidth: true
            Layout.maximumWidth: Room.line
            visible: text !== ""
            text: speedReport.advice
            font.pixelSize: Room.controlSize
            font.weight: Font.Medium
        }
        Repeater {
            model: compare.results.length
            ColumnLayout {
                id: result
                required property int index
                readonly property var one: compare.results[index] || ({ key: "", id: "", model: "", name: "", through: "", day: "", problem: "" })
                readonly property bool timed: one.first > 0
                readonly property bool used: compare.current === one.id && (compare.all.find(ai => ai.id === one.id) || {}).model === one.model
                readonly property var facts: [
                    qsTr("between %1 and %2 s").arg(compare.seconds(one.fastest || 0)).arg(compare.seconds(one.slowest || 0)),
                    one.whole > 0 ? qsTr("whole request after %1 s").arg(compare.seconds(one.whole)) : "",
                    qsTr("%1 of %2 right").arg(one.right || 0).arg(one.asked || 0),
                    // Some work that out at length, which the middle one of all doesn't show.
                    one.aimed > 0 ? (one.found > 1.5 * one.first ? qsTr("found %1 of %2 places in the picture, after %3 s").arg(one.hit).arg(one.aimed).arg(compare.seconds(one.found))
                                                                 : qsTr("found %1 of %2 places in the picture").arg(one.hit).arg(one.aimed)) : one.asked > 0 ? qsTr("gets no places in the picture to press") : "",
                    one.late > 0 ? qsTr("%1 without an answer in time").arg(one.late) : ""
                ].filter(fact => fact !== "")

                objectName: "speed-" + index
                Layout.fillWidth: true
                spacing: 5
                Accessible.role: Accessible.Grouping
                Accessible.name: one.name + ", " + one.through + ": " + (timed ? qsTr("begins after %1 seconds").arg(compare.seconds(one.first)) + ", " + facts.join(", ") : one.problem)

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    Words {
                        objectName: "speedName"
                        Layout.fillWidth: true
                        text: qsTr("%1 · %2").arg(result.one.name).arg(result.one.through)
                        font.pixelSize: Room.controlSize
                        font.weight: Font.Medium
                    }
                    Words {
                        objectName: "speedFirst"
                        visible: result.timed
                        text: qsTr("%1 s").arg(compare.seconds(result.one.first || 0))
                        font.pixelSize: Room.controlSize
                        font.weight: Font.DemiBold
                    }
                    Words {
                        Layout.preferredWidth: use.implicitWidth
                        visible: result.used
                        text: qsTr("In use")
                        horizontalAlignment: Text.AlignHCenter
                        color: Look.quiet
                        font.pixelSize: Room.helpSize
                    }
                    RoomButton {
                        id: use
                        objectName: "useThis"
                        visible: !result.used
                        enabled: !compare.running
                        look: "plain"
                        text: qsTr("Use")
                        Accessible.name: qsTr("Use %1").arg(result.one.name)
                        onClicked: compare.wanted(result.one.id, result.one.model)
                    }
                }
                Item {
                    Layout.fillWidth: true
                    visible: result.timed
                    implicitHeight: 6
                    Rectangle {
                        anchors.fill: parent
                        radius: Math.min(3, theme.radius)
                        color: Look.raised
                    }
                    Rectangle {
                        anchors.left: parent.left
                        width: compare.most > 0 ? Math.max(4, parent.width * (result.one.first || 0) / compare.most) : 0
                        height: parent.height
                        radius: Math.min(3, theme.radius)
                        color: theme.accent
                    }
                }
                Words {
                    objectName: "speedFacts"
                    Layout.fillWidth: true
                    visible: result.timed
                    text: result.facts.concat([compare.day(result.one.day || "2026-1-1")]).join(" · ")
                    color: Look.quiet
                    font.pixelSize: Room.helpSize
                }
                SignedLine {
                    objectName: "speedProblem"
                    Layout.fillWidth: true
                    visible: !!result.one.problem
                    sign: "warning"
                    words: result.one.problem || ""
                    tone: Look.quiet
                }
            }
        }
        Words {
            Layout.fillWidth: true
            Layout.maximumWidth: Room.line
            text: qsTr("The seconds are until it begins, the middle one of all requests. A few tenths more or less mean little, and it differs through the day. These requests are easy: how smart a model is with harder ones, this doesn't say.")
            color: Look.quiet
            font.pixelSize: Room.helpSize
            lineHeight: 1.15
        }
        RowLayout {
            spacing: 10
            RoomButton {
                objectName: "copySpeeds"
                sign: "copy"
                text: qsTr("Copy")
                onClicked: speedReport.copy()
            }
            RoomButton {
                objectName: "clearSpeeds"
                sign: "trash"
                enabled: !compare.running
                text: qsTr("Clear")
                onClicked: speedReport.clear()
            }
        }
    }
}
