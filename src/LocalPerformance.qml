import QtQuick
import QtQuick.Layouts

// How the chosen model on a server of one's own is asked to work: a switch that
// leaves it to Omargo, a search for what suits this model on this PC, and with the
// switch off every setting by itself. Not every server can be asked everything:
// what isn't in "tuning" isn't shown.
// A search and a comparison are the program's own: they go on without this page,
// and are there again when somebody comes back.
ColumnLayout {
    id: local

    required property ProviderStanding stands
    // The model is being tested, and has no time for anything else.
    property bool testing: false
    // What was said about it before is no longer about how it is.
    signal tuned()
    signal grown(newest: Item)

    readonly property var info: stands.info
    readonly property string ai: info.id || ""
    readonly property var tuning: Object.keys(info.tuning || {}).length > 0 ? info.tuning : null
    readonly property bool automatic: tuning !== null && tuning.automatic === true
    readonly property var found: tuning ? tuning.found || null : null
    readonly property var search: info.search || ({})
    readonly property bool searching: search.running === true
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

    function each(seconds: real): string {
        return seconds < 1.5 ? qsTr("about a second each") : qsTr("about %1 seconds each").arg(Math.round(seconds));
    }

    // What is in use now, and where that comes from.
    function standing(): string {
        const day = found ? stands.day(found.on) : "";
        if (!automatic)
            return searching ? qsTr("You choose the settings. Omargo is still looking for the best ones, and uses those once you turn this on.")
                : found ? qsTr("You choose the settings. Turn this on to use what Omargo found on %1.").arg(day)
                        : qsTr("You choose the settings. Turn this on to leave that to Omargo.");
        if (!found)
            return tuning && tuning.from === "shipped"
                ? qsTr("These worked best for this model on a PC with a 6 GB graphics card. Omargo can find out what works best on yours.")
                : qsTr("This model wasn't tried out yet, so it works with the standard settings. Omargo can find out what works best.");
        if (found.old)
            return qsTr("This model was updated after its settings were found on %1. It keeps them, but find them again to be sure.").arg(day);
        if (found.right === 0)
            return found.late >= found.of / 2
                ? qsTr("On %1 this model was too slow to answer most of the made-up tasks within a minute, so it works with the usual settings for it. A smaller model may do better.").arg(day)
                : qsTr("On %1 this model got none of the made-up tasks right, so it works with the usual settings for it. Another model may do better.").arg(day);
        if (found.right <= found.of / 2)
            return qsTr("The best that Omargo found on %1, but only %2 of %3 made-up tasks were right. Another model may do better.").arg(day).arg(found.right).arg(found.of);
        return qsTr("Found on %1: %2 of %3 made-up tasks right, %4.").arg(day).arg(found.right).arg(found.of).arg(each(found.seconds));
    }

    // How far the search is, or what it takes.
    function searchLine(): string {
        const best = search.best || null;
        if (!searching)
            return qsTr("This takes a few minutes, and on a slow PC half an hour or more. It only uses made-up tasks, nothing from your screen.");
        if (search.stage === "waiting")
            return qsTr("Waiting until Omargo is done with your request.");
        if (search.stage === "loading")
            return qsTr("Checking how much of the model fits on the graphics card…");
        if (search.stage === "checking")
            return qsTr("Checking the best one once more, with new pictures.");
        return qsTr("Trying way %1 of at most %2.").arg(search.way).arg(search.ways) + " "
            + (best ? qsTr("Best so far: %1 of %2 right, %3.").arg(best.right).arg(best.of).arg(each(best.seconds)) + " " : "") + qsTr("You can close this window.");
    }

    function nameOf(score: var): string {
        return score.name === "now" ? qsTr("Your settings") : score.name === "usual" ? qsTr("Standard settings") : qsTr("What Omargo would choose");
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
            : better.name === "usual" ? qsTr("The button “%1” above sets it that way.").arg(resetButton.text) : qsTr("Turn on “%1” to use it.").arg(choosing.title));
    }

    SettingRow {
        id: choosing
        whole: true
        line: true
        title: qsTr("Choose the settings for me")
        about: local.standing()
        end: OnOff {
            id: chooser
            objectName: "automatic"
            text: choosing.title
            checked: local.automatic
            onToggled: {
                local.tuned();
                providers.setAutomatic(local.ai, checked);
            }
        }

        // A search that was begun can be stopped, whoever chooses by now.
        RoomButton {
            objectName: "findBest"
            visible: local.automatic || local.searching
            enabled: local.searching || !(local.running || local.testing)
            // Gone from sight it would still get the keys.
            onVisibleChanged: if (!visible && activeFocus) chooser.forceActiveFocus(Qt.TabFocusReason)
            look: !local.searching && local.found && !local.found.old ? "quiet" : "plain"
            text: local.searching ? qsTr("Stop") : local.found && !local.found.old ? qsTr("Find them again") : qsTr("Find the best settings")
            onClicked: {
                if (local.searching) {
                    providers.stopFinding(local.ai);
                } else {
                    local.tuned();
                    providers.findBest(local.ai);
                }
            }
        }
        Words {
            objectName: "searchLine"
            Layout.fillWidth: true
            Layout.maximumWidth: Room.line
            visible: local.automatic || local.searching
            text: local.searchLine()
            color: Look.quiet
            font.pixelSize: Room.helpSize
            lineHeight: 1.15
        }
        SignedLine {
            objectName: "searchNote"
            readonly property string text: words
            visible: words !== "" && !local.searching
            sign: "warning"
            words: local.search.message || ""
        }
        SignedLine {
            objectName: "pressing"
            readonly property string text: words
            readonly property var tried: local.tuning ? local.tuning.tried || null : null
            // As always, nobody asks how well it does.
            visible: !!local.tuning && (tried !== null || !local.tuning.points)
            sign: !tried ? "shield" : tried.ok ? "check" : local.tuning && local.tuning.points ? "warning" : "shield"
            ink: tried && tried.ok ? Look.good : Look.quiet
            words: !tried ? qsTr("It only presses controls that the app names. “%1” finds out whether it can also press at a place in a picture.")
                                .arg(local.automatic ? qsTr("Find the best settings") : qsTr("Compare"))
                : (tried.ok ? qsTr("It hit %1 of %2 buttons in a picture, so it may also press at a place in one.")
                    : local.tuning.points ? qsTr("It hit only %1 of %2 buttons in a picture. With the settings you chose it may still press at a place in one, and miss.")
                                          : qsTr("It hit only %1 of %2 buttons in a picture, so it only presses controls that the app names.")).arg(tried.hits).arg(tried.of)
        }
    }

    SettingRow {
        objectName: "ownSettings"
        whole: true
        line: true
        visible: !!local.tuning && !local.automatic
        title: qsTr("Your settings")
        about: qsTr("For this model on this server only. Changes count from the next request on.")
        end: RoomButton {
            id: resetButton
            objectName: "resetTuning"
            look: "quiet"
            enabled: !!local.tuning && !local.tuning.usual
            text: qsTr("Standard settings")
            onClicked: {
                local.tuned();
                providers.resetTuning(local.ai);
            }
        }
    }

    GridLayout {
        Layout.fillWidth: true
        visible: !!local.tuning && !local.automatic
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
                choices: (local.tuning ? local.tuning.contexts || [] : []).map(size => ({ id: String(size), name: qsTr("%1 tokens").arg(size.toLocaleString(Qt.locale("en_US"), "f", 0)), fits: true, note: "" }))
                value: local.tuning ? String(local.tuning.context) : ""
                Accessible.name: qsTr("Context") + ", " + text
                onPicked: id => local.tune("context", Number(id))
            }
        }
        SettingRow {
            line: true
            visible: local.has("compact")
            title: qsTr("Compact controls")
            about: qsTr("A plain request about one button or field goes out as a short list of names, without a picture. When you say the full name of the only one, Omargo doesn't ask the model at all.")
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
        visible: !!local.tuning && !local.automatic
        title: qsTr("Compare")
        about: local.running ? qsTr("Giving it made-up tasks. This can take several minutes. %1 of %2 are done.").arg(local.done).arg(24)
            : !local.tuning || !local.tuning.against ? qsTr("Your settings are the standard ones, so there is nothing to compare them with yet.")
            : local.tuning.against === "best" ? qsTr("Twelve made-up tasks with your settings, and the same twelve with the ones Omargo would choose. This can take several minutes.")
                                              : qsTr("Twelve made-up tasks with your settings, and the same twelve with the standard settings. This can take several minutes.")
        end: RoomButton {
            objectName: "compare"
            enabled: local.running || (!local.searching && !local.testing && !!local.tuning && !!local.tuning.against)
            text: local.running ? qsTr("Cancel") : qsTr("Compare")
            onClicked: {
                if (local.running)
                    providers.cancelComparing(local.ai);
                else
                    providers.compare(local.ai);
            }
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
