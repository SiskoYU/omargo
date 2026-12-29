import QtQuick
import QtQuick.Layouts

// How the chosen model on a server of one's own is asked to work, and what that
// makes of it. Not every server can be asked everything: what isn't in "tuning"
// isn't shown.
// The comparison is the program's own: it goes on without this page, and is
// there again when somebody comes back.
ColumnLayout {
    id: local

    required property var info
    // What was said about it before is no longer about how it is.
    signal tuned()
    signal grown(newest: Item)

    readonly property string ai: info.id || ""
    readonly property var tuning: Object.keys(info.tuning || {}).length > 0 ? info.tuning : null
    readonly property var comparison: info.comparison || ({})
    readonly property bool running: comparison.running === true
    readonly property var scores: comparison.scores || []
    readonly property string message: comparison.message || ""
    readonly property int done: scores.reduce((sum, score) => sum + score.points + score.choices, 0)

    objectName: "tuning"
    spacing: 0

    function has(option: string): bool {
        return tuning !== null && tuning[option] !== undefined;
    }

    function tune(option: string, value: var) {
        tuned();
        providers.tune(ai, option, value);
    }

    function nameOf(score: var): string {
        return score.name === "now" ? qsTr("As it is set now") : score.name === "usual" ? qsTr("As always") : qsTr("With the small-model settings");
    }

    // Which of the two did better, once both did everything, and how to get it.
    function verdict(): string {
        const [now, other] = scores;
        if (running || !now || !other || now.points === 0 || now.points !== other.points || now.choices !== other.choices)
            return "";
        const lead = now.pointed + now.chosen - other.pointed - other.chosen;
        const close = Math.abs(now.seconds - other.seconds) < 0.1 * Math.max(now.seconds, other.seconds);
        if (lead === 0 && close)
            return qsTr("Both did equally well with these tasks. You can leave it as it is.");
        const better = lead > 0 || (lead === 0 && now.seconds < other.seconds) ? now : other;
        const said = (lead === 0 ? qsTr("Both got as many right, and “%1” was quicker.") : qsTr("“%1” got more of these tasks right.")).arg(nameOf(better));
        return said + " " + (better === now ? qsTr("You can leave it as it is.")
            : qsTr("“%1” above sets it that way.").arg(better.name === "usual" ? resetButton.text : presetButton.text));
    }

    SettingRow {
        whole: true
        line: true
        title: qsTr("Local performance")
        about: qsTr("For this model on this server only. Changes count from the next request on.")
        // Beside each other, or under each other where even the whole width is too little.
        end: Item {
            implicitWidth: presetButton.implicitWidth + 8 + resetButton.implicitWidth
            implicitHeight: both.implicitHeight
            Layout.fillWidth: true
            Flow {
                id: both
                width: parent.width
                spacing: 8
                RoomButton {
                    id: presetButton
                    objectName: "preset"
                    enabled: !!local.tuning && !local.tuning.suggested
                    text: local.tuning && local.tuning.measured ? qsTr("Use the measured settings") : qsTr("Use the small-model settings")
                    onClicked: providers.preset(local.ai)
                }
                RoomButton {
                    id: resetButton
                    objectName: "resetTuning"
                    look: "quiet"
                    enabled: !!local.tuning && (!local.tuning.usual || !!local.tuning.tried)
                    text: qsTr("Back to normal")
                    onClicked: providers.resetTuning(local.ai)
                }
            }
        }
    }

    GridLayout {
        Layout.fillWidth: true
        columns: Room.columns
        columnSpacing: Room.columnGap
        rowSpacing: 0
        uniformCellWidths: true

        SettingRow {
            line: true
            visible: local.has("direct")
            title: qsTr("Direct response")
            about: local.tuning && local.tuning.canBeDirect ? qsTr("Answers without thinking first. Much sooner, and less careful with long tasks.")
                                                            : qsTr("This model can't be asked to leave out its thinking.")
            end: OnOff {
                objectName: "direct"
                text: qsTr("Direct response")
                enabled: !!local.tuning && !!local.tuning.canBeDirect
                checked: !!local.tuning && !!local.tuning.canBeDirect && local.tuning.direct
                onToggled: local.tune("direct", checked)
            }
        }
        SettingRow {
            line: true
            visible: local.has("context")
            title: qsTr("Context")
            about: qsTr("How much of a conversation it holds. Less takes less memory; more is for long tasks.")
            end: Picker {
                objectName: "context"
                choices: [{ id: "8192", name: qsTr("8,192 tokens"), fits: true, note: "" }, { id: "16384", name: qsTr("16,384 tokens"), fits: true, note: "" }]
                value: local.tuning ? String(local.tuning.context) : ""
                Accessible.name: qsTr("Context") + ", " + text
                onPicked: id => local.tune("context", Number(id))
            }
        }
        SettingRow {
            line: true
            visible: local.has("compact")
            title: qsTr("Compact controls")
            about: qsTr("A plain request about one button or field goes out as a short list of names, without a picture.")
            end: OnOff {
                objectName: "compact"
                text: qsTr("Compact controls")
                checked: !!local.tuning && !!local.tuning.compact
                onToggled: local.tune("compact", checked)
            }
        }
        SettingRow {
            line: true
            visible: local.has("normalized")
            title: qsTr("Normalized coordinates")
            about: qsTr("Places in a picture go from 0 to 1000 instead of in pixels. Some models point far better that way, others don't.")
            end: OnOff {
                objectName: "normalized"
                text: qsTr("Normalized coordinates")
                checked: !!local.tuning && !!local.tuning.normalized
                onToggled: local.tune("normalized", checked)
            }
        }
        SettingRow {
            line: true
            visible: local.has("steady")
            title: qsTr("Steady answers")
            about: qsTr("Always its likeliest answer, without the variation meant for conversation. Better for numbers and places.")
            end: OnOff {
                objectName: "steady"
                text: qsTr("Steady answers")
                checked: !!local.tuning && !!local.tuning.steady
                onToggled: local.tune("steady", checked)
            }
        }
    }

    SettingRow {
        whole: true
        line: true
        title: qsTr("Compare")
        about: local.running ? qsTr("Giving it made-up tasks. This can take several minutes. %1 of %2 are done.").arg(local.done).arg(18)
                             : qsTr("Nine made-up tasks as it is set now, and the same nine the other way.")
        end: RoomButton {
            objectName: "compare"
            text: local.running ? qsTr("Cancel") : qsTr("Compare")
            onClicked: {
                if (local.running)
                    providers.cancelComparing(local.ai);
                else
                    providers.compare(local.ai);
            }
        }

        SignedLine {
            objectName: "pressing"
            readonly property string text: words
            readonly property var tried: local.tuning ? local.tuning.tried || null : null
            visible: !!local.tuning && (!!local.tuning.compact || !!local.tuning.normalized)
            sign: tried && tried.ok ? "check" : "shield"
            ink: tried && tried.ok ? Look.good : Look.quiet
            words: !tried ? qsTr("It only presses controls that the app names. “Compare” finds out whether it can also press at a place in a picture.")
                : tried.ok ? qsTr("It hit %1 of %2 buttons in a picture, so it may also press at a place in one.").arg(tried.hits).arg(tried.of)
                           : qsTr("It hit only %1 of %2 buttons in a picture, so it only presses controls that the app names.").arg(tried.hits).arg(tried.of)
        }
        ColumnLayout {
            id: results
            objectName: "scores"
            readonly property bool any: local.scores.length > 0
            Layout.fillWidth: true
            Layout.topMargin: 6
            visible: any || local.message !== ""
            spacing: 12
            onAnyChanged: if (any) local.grown(this)

            GridLayout {
                Layout.fillWidth: true
                visible: results.any
                columns: width >= 520 ? 2 : 1
                columnSpacing: 16
                rowSpacing: 10
                uniformCellWidths: true
                Repeater {
                    // Always the two, so that news about them doesn't make them again.
                    model: 2
                    ComparedSetup {
                        required property int index
                        readonly property var one: local.scores[index] || null
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignTop
                        visible: one !== null
                        score: one || ({})
                        title: one ? local.nameOf(one) : ""
                        running: local.running
                        // As long as it is known of one, the other says so when it isn't.
                        placed: local.scores.some(score => score.onCard >= 0)
                    }
                }
            }
            Words {
                objectName: "verdict"
                Layout.fillWidth: true
                Layout.maximumWidth: Room.line
                visible: text !== ""
                text: local.verdict()
                font.pixelSize: Room.controlSize
                lineHeight: 1.15
            }
            Words {
                objectName: "comparison"
                Layout.fillWidth: true
                Layout.maximumWidth: Room.line
                visible: text !== ""
                text: local.message
                color: Look.quiet
                font.pixelSize: Room.helpSize
            }
        }
    }
}
